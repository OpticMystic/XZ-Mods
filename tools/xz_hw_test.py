#!/usr/bin/env python3
"""Drive and check a real XDJ-XZ over Ethernet, through the XZ Mods developer bridge (docs/DEV-BRIDGE.md).

The bridge is off unless the USB stick the unit started from holds VJTOOLS/dev-bridge.token.

    python3 tools/xz_hw_test.py new-token /Volumes/DEVSTICK        # writes the token to the stick and to your computer
    export XZ_HOST=192.168.1.40
    python3 tools/xz_hw_test.py status
    python3 tools/xz_hw_test.py screenshot screen.png
    python3 tools/xz_hw_test.py press PLAY --deck 1
    python3 tools/xz_hw_test.py jog --deck 1 --delta 60 --ms 500
    python3 tools/xz_hw_test.py tap 770 10
    python3 tools/xz_hw_test.py logs session
    python3 tools/xz_hw_test.py download-rec --check
    python3 tools/xz_hw_test.py ota-reload libxz-mods-development.so
    python3 tools/xz_hw_test.py self-test

Results go to standard output (JSON with --json), reasons to standard error. Exit codes: 0 done, 1 a check failed or
the unit refused, 2 wrong use, 3 no connection. Standard library only.
"""
import argparse
import array
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import re
import secrets
import socket
import struct
import sys
import time
import zlib

PORT = 46711
VERSION = 1
TOKEN_FIELD = 128
STATUS, SCREEN, OP, TAP, FILES, GET, OTA_PUT, OTA_APPLY, STEMS_PUT = range(1, 10)
WIDTH, HEIGHT = 800, 480
LIBRARY, IMAGE = 1, 2
OP_RAW_KEY = OP_JOG = 27      # deck 4 is one key, deck 0/1 a turn of that platter (bench_keys.h)
OP_EXTRA_EVENT = 34
PRESS, RELEASE, ROTATE, TAP_KEY, HOLD_KEY = 0, 2, 4, 0x10, 0x20
HOLD_MAX_MS = 3000
RATE = 44100

# Key codes of firmware 1.26 (mods/deck_select.c, mods/bench_keys.h). A deck key goes to the side of the player
# (--deck 1 left, 2 right) and reaches the deck that side drives, as a finger's press does.
DECK_KEYS = {
    'PLAY': 0x4101, 'CUE': 0x4102, 'SHIFT': 0x4103, 'VINYL': 0x4104, 'TEMPO_RANGE': 0x4107, 'MASTER_TEMPO': 0x4108,
    'TEMPO_RESET': 0x4109, 'LOOP_IN': 0x410d, 'LOOP_OUT': 0x410e, 'RELOOP': 0x410f, 'REVERSE': 0x4110, 'SLIP': 0x4111,
    'PAD_MODE_1': 0x4114, 'PAD_MODE_2': 0x4115, 'PAD_MODE_3': 0x4116, 'PAD_MODE_4': 0x4117, '4BEAT': 0x4118,
    **{f'PAD{n}': 0x4118 + n for n in range(1, 9)},
    'SEARCH_FWD': 0x4121, 'SEARCH_BACK': 0x4122, 'DELETE': 0x4126, 'MEMORY': 0x4127, 'TRACK_NEXT': 0x4212,
    'TRACK_PREV': 0x4213, 'JOG_TOUCH': 0x4306, 'TIME_MODE': 0x430b, 'QUANTIZE': 0x430c, 'LOAD': 0x430f, 'MASTER': 0x4312,
    'SYNC': 0x4313, 'CALL_NEXT': 0x4324, 'CALL_PREV': 0x4325,
}
GLOBAL_KEYS = {'BROWSE': 0x209, 'TAG_LIST': 0x20a, 'MASTER_REC': 0x401, 'TRACK_MARK': 0x402, 'SELECTOR': 0x4207,
               'BACK': 0x4208, 'TAG_TRACK': 0x420c}


# The unit's errno numbers are Linux's; this computer's may differ.
ERRORS = {2: 'not there', 10: 'did not start', 11: 'try again', 13: 'not allowed', 16: 'busy', 22: 'not valid', 28: 'no space', 95: 'not supported',
          110: 'timed out', 116: 'another track is loaded now'}


class Refused(Exception):
    """The unit answered with an error."""
    def __init__(self, status, text):
        self.status, self.text = status, text
        super().__init__(f'{ERRORS.get(-status, "error")} ({status}){": " + text if text else ""}')


class Bridge:
    """One connection. Every request carries the token; every reply's payload is checked against its SHA-256."""

    def __init__(self, host, token, port=PORT, timeout=15.0):
        if not 16 <= len(token) <= TOKEN_FIELD or not re.fullmatch(r'[!-~]+', token):
            raise ValueError('a token has 16 to 128 printable characters without spaces')
        self.host, self.port, self.token, self.timeout = host, port, token, timeout
        self.sock, self.id = None, secrets.randbelow(1 << 30)

    def connect(self):
        if self.sock is None:
            self.sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
            self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        if self.sock is not None:
            self.sock.close()
            self.sock = None

    def __enter__(self):
        self.connect()
        return self

    def __exit__(self, *_):
        self.close()

    def _exact(self, count):
        data = bytearray()
        while len(data) < count:
            part = self.sock.recv(min(count - len(data), 1 << 16))
            if not part:
                raise ConnectionError('the unit closed the connection')
            data += part
        return bytes(data)

    def request(self, command, payload=b'', stream=None, sink=None):
        """payload, then stream's bytes. The reply's payload is returned, or written to sink as it comes."""
        self.connect()
        self.id = self.id % 0x7fffffff + 1
        size = len(payload) + (stream[1] if stream else 0)
        try:
            self.sock.sendall(struct.pack('<4sHHIIQ', b'XZDV', VERSION, command, self.id, 0, size) +
                              self.token.encode('ascii').ljust(TOKEN_FIELD, b'\0') + payload)
            if stream:
                with contextlib.suppress(BrokenPipeError, ConnectionResetError):  # an early refusal: read why
                    while part := stream[0].read(1 << 16):
                        self.sock.sendall(part)
            magic, version, echoed, number, status, length = struct.unpack('<4sHHIiQ', self._exact(24))
            if magic != b'XZDR' or version != VERSION or echoed != command or number != self.id:
                raise ConnectionError('that is not an answer of the developer bridge')
            digest, left, kept = hashlib.sha256(), length, bytearray()
            while left:
                part = self._exact(min(left, 1 << 16))
                digest.update(part)
                left -= len(part)
                if sink and not status:
                    sink.write(part)
                else:
                    kept += part
            if length and self._exact(32) != digest.digest():
                raise ConnectionError('the answer was damaged on the way (SHA-256)')
        except BaseException:
            self.close()                 # the stream is at an unknown place
            raise
        if status:
            if command in (OTA_PUT, STEMS_PUT) or status == -13:
                self.close()
            raise Refused(status, kept.decode('utf-8', 'replace'))
        return length if sink else bytes(kept)

    # -- the commands

    def status(self):
        return json.loads(self.request(STATUS))

    def screen(self):
        pixels = self.request(SCREEN)
        if len(pixels) != WIDTH * HEIGHT * 2:
            raise ConnectionError('the screen has the wrong size')
        return pixels

    def op(self, op, deck=4, *args):
        """A bench operation (bench_keys.h). Its four results; Refused when the player refuses it."""
        args = [*args, 0, 0, 0, 0][:4]
        status, *result = struct.unpack('<5i', self.request(OP, struct.pack('<II4i', op, deck, *args)))
        if status:
            raise Refused(status, f'operation {op} on deck {deck}')
        return result

    def key(self, code, how, channel, value=0):
        return self.op(OP_RAW_KEY, 4, code, how, channel, value)

    def tap(self, x, y, hold_ms=80):
        self.request(TAP, struct.pack('<HHI', x, y, hold_ms))

    def files(self):
        return json.loads(self.request(FILES))['recordings']

    def get(self, name, sink):
        return self.request(GET, name.encode('ascii'), sink=sink)

    def upload(self, path, kind):
        path = Path(path)
        with path.open('rb') as f:
            sha = hashlib.file_digest(f, 'sha256').digest() if hasattr(hashlib, 'file_digest') else hashlib.sha256(f.read()).digest()
            f.seek(0)
            self.request(OTA_PUT, struct.pack('<II', kind, 0) + sha, stream=(f, path.stat().st_size))
        return sha

    def sticks(self):
        """The partitions on the USB ports, as "usb2/sdb1"."""
        return json.loads(self.request(FILES)).get('sticks', [])

    def put_stem_file(self, name, path):
        """A new file of XZ_STEMS: name is usbN/<partition>/index.json or usbN/<partition>/<set>/<file>."""
        path = Path(path)
        with path.open('rb') as f:
            sha = hashlib.sha256(f.read()).digest()
            f.seek(0)
            self.request(STEMS_PUT, name.encode('ascii').ljust(96, b'\0') + sha, stream=(f, path.stat().st_size))

    def apply(self, kind, sha, force=False):
        return json.loads(self.request(OTA_APPLY, struct.pack('<II', kind, 1 if force else 0) + sha))


# ---------------------------------------------------------------- pictures

def png(pixels):
    """RGB565, little endian, 800 x 480 -> PNG."""
    words = array.array('H')
    words.frombytes(pixels)
    if sys.byteorder == 'big':
        words.byteswap()
    colour = {}
    rows = bytearray()
    for y in range(HEIGHT):
        rows.append(0)
        for w in words[y * WIDTH:(y + 1) * WIDTH]:
            rgb = colour.get(w)
            if rgb is None:
                r, g, b = w >> 11, w >> 5 & 63, w & 31
                rgb = colour[w] = bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
            rows += rgb

    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', WIDTH, HEIGHT, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(bytes(rows), 6)) + chunk(b'IEND', b''))


# ---------------------------------------------------------------- ears

# From tools/check_recording_gaps.py, word for word (mods/tests/verify_dev_bridge.py compares them), so that a copy of
# this one file in ~/.local/bin can check recordings too.

RING, BLOCK, LOOP, PAGE = 1000000, 64, 128, 512
SURE = 90  # equal frames in a row that need no block edge


def frames(path):
    data = open(path, "rb").read()
    at = data.find(b"data")
    if data[:4] != b"RIFF" or at < 0 or struct.unpack("<H", data[22:24])[0] != 2 or struct.unpack("<H", data[34:36])[0] != 16:
        sys.exit(path + ": not a 16-bit stereo WAV file")
    pcm = array.array("h")
    pcm.frombytes(data[at + 8:at + 8 + (len(data) - at - 8) // 4 * 4])
    if sys.byteorder == "big":
        pcm.byteswap()
    return pcm


def gaps(pcm):
    """(first frame after the stall, frames until the sound goes on) of each."""
    found, run, loud, exact = [], 0, 0, 0
    back = 2 * LOOP
    for n in range(LOOP, len(pcm) // 2 + 1):
        i = 2 * n
        if n < len(pcm) // 2 and -3 < pcm[i] - pcm[i - back] < 3 and -3 < pcm[i + 1] - pcm[i + 1 - back] < 3:
            run += 1
            exact += pcm[i] == pcm[i - back] and pcm[i + 1] == pcm[i + 1 - back] and pcm[i:i + 2] != pcm[i - 2:i]
            loud = max(loud, abs(pcm[i]), abs(pcm[i + 1]))
            continue
        if run >= 24 and loud > 600:
            start = n - run
            sure = start % BLOCK == 0 or exact >= SURE
            if found and start - found[-1][1] <= LOOP + 2:
                found[-1][1] = n
                found[-1][2] |= sure and exact >= SURE
            else:
                found.append([start, n, sure])
        run = loud = exact = 0
    return [(start - LOOP, end - start + LOOP) for start, end, sure in found if sure]


def dbfs(value):
    import math
    return round(20 * math.log10(value / 32768), 1) if value > 0 else None


def check_recording(path):
    """Dropouts, clicks and level of a MASTER REC file. ok is False for a dropout, a click or a silent file.

    repeats   the player's audio stood still and its hardware played 128 frames again (check_recording_gaps.py)
    holes     exact digital zero for 1 ms to 1 s with sound right before and after it
    clicks    one step between two samples far above every step around it, louder than -24 dBFS"""
    import math
    pcm = frames(str(path))
    count = len(pcm) // 2
    repeats = [(start, length) for start, length in gaps(pcm)] if count > 256 else []
    left, right = pcm[0::2], pcm[1::2]
    total = sum(v * v for v in pcm)
    peak = max(max(pcm, default=0), -min(pcm, default=0))

    holes, clicks = [], []
    run = 0
    for n in range(count + 1):
        if n < count and not left[n] and not right[n]:
            run += 1
            continue
        if 44 <= run <= RATE and n - run >= 64 and n + 64 <= count:
            before, after = pcm[2 * (n - run - 64):2 * (n - run)], pcm[2 * n:2 * (n + 64)]
            if max(map(abs, before)) > 600 and max(map(abs, after)) > 600:
                holes.append((n - run, run))
        run = 0
    for side in (left, right):
        step = array.array('i', (b - a for a, b in zip(side, side[1:])))
        for at in range(0, len(step), 512):
            block = step[at:at + 512]
            top = max(max(block), -min(block))
            if top < 2048:
                continue
            i = at + next(k for k, v in enumerate(block) if abs(v) == top)
            around = [abs(v) for v in step[max(0, i - 64):max(0, i - 2)]] + [abs(v) for v in step[i + 3:i + 65]]
            if around and top > 8 * max(max(around), 128):
                clicks.append(i + 1)
    clicks = sorted(set(clicks))
    edges = [edge for start, length in holes + repeats for edge in (start, start + length)]
    clicks = [c for c in clicks if all(abs(c - e) > 4 for e in edges)]   # a hole's own edges are the hole's

    def seconds(frames):
        return round(frames / RATE, 4)
    rms = math.sqrt(total / len(pcm)) if pcm else 0.0
    return {'file': str(path), 'seconds': seconds(count), 'rms_dbfs': dbfs(rms), 'peak_dbfs': dbfs(peak),
            'clipped_samples': sum(1 for v in pcm if v in (32767, -32768)),
            'repeats': [{'at': seconds(s), 'ms': round(n / RATE * 1000, 1)} for s, n in repeats],
            'holes': [{'at': seconds(s), 'ms': round(n / RATE * 1000, 1)} for s, n in holes],
            'clicks': [seconds(c) for c in clicks],
            'ok': bool(count) and rms > 3 and not repeats and not holes and not clicks}


# ---------------------------------------------------------------- commands

def token_store():
    return Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'xz-mods' / 'dev-bridge.token'


def read_token(args):
    if os.environ.get('XZ_DEV_TOKEN') and not args.token_file:
        return os.environ['XZ_DEV_TOKEN'].strip()
    path = args.token_file or token_store()
    try:
        return path.read_text(encoding='ascii').strip()
    except OSError:
        raise SystemExit(f'No token: {path} cannot be read. Run new-token, or set XZ_DEV_TOKEN or --token-file.')


def write_private(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(handle, 'w', encoding='ascii') as f:
        f.write(text)


def new_token(args):
    if not args.stick.is_dir():
        raise SystemExit(f'{args.stick} is not a folder')
    token = secrets.token_urlsafe(32)
    target = args.stick / 'VJTOOLS' / 'dev-bridge.token'
    write_private(target, token + '\n')
    store = args.token_file or token_store()
    write_private(store, token + '\n')
    print(f'{target}\n{store}')
    print('A unit started from this stick now opens the developer bridge. Delete the first file to turn it off again.', file=sys.stderr)
    return 0


def show(args, data, text=None):
    print(json.dumps(data, indent=2) if args.json or text is None else text)


def key_of(name, deck):
    name = name.upper().replace('-', '_').replace(' ', '_')
    if name in DECK_KEYS:
        if deck is None:
            raise SystemExit(f'{name} is a deck key: add --deck 1 (left side) or --deck 2 (right side)')
        return DECK_KEYS[name], deck
    if name in GLOBAL_KEYS:
        return GLOBAL_KEYS[name], 0
    raise SystemExit(f'Unknown button {name}. Known: {", ".join([*DECK_KEYS, *GLOBAL_KEYS])}')


def cmd_status(bridge, args):
    show(args, bridge.status())
    return 0


def cmd_screenshot(bridge, args):
    pixels = bridge.screen()
    args.output.write_bytes(pixels if args.output.suffix in ('.raw', '.rgb565') else png(pixels))
    show(args, {'file': str(args.output), 'sha256': hashlib.sha256(pixels).hexdigest()}, str(args.output))
    return 0


def cmd_press(bridge, args):
    if not 0 <= args.hold <= HOLD_MAX_MS:
        raise SystemExit(f'--hold is 0 to {HOLD_MAX_MS} ms')
    code, channel = key_of(args.button, args.deck)
    shifted = [key_of('SHIFT', args.deck or 1)] if args.shift else []
    for modifier, side in shifted:
        bridge.key(modifier, PRESS, side)
    try:
        for n in range(args.times):
            if args.hold:
                bridge.key(code, HOLD_KEY, channel, args.hold)
                time.sleep(args.hold / 1000 + 0.05)
            else:
                bridge.key(code, TAP_KEY, channel)
            if n + 1 < args.times:
                time.sleep(args.gap / 1000)
    finally:
        for modifier, side in shifted:
            bridge.key(modifier, RELEASE, side)
    show(args, {'button': args.button.upper(), 'code': hex(code), 'times': args.times}, 'pressed')
    return 0


def cmd_turn(bridge, args):
    bridge.op(21, 4, 4, args.steps)
    show(args, {'steps': args.steps}, 'turned')
    return 0


def cmd_jog(bridge, args):
    speed = args.speed if args.speed is not None else (1.0 if args.delta > 0 else -1.0)
    bits, = struct.unpack('<i', struct.pack('<f', speed))
    touch = DECK_KEYS['JOG_TOUCH']
    if args.touch:
        bridge.key(touch, PRESS, args.deck)
    try:
        bridge.op(OP_JOG, args.deck - 1, args.delta, bits, args.ms, 0)
        time.sleep(args.ms / 1000 + 0.05)
    finally:
        if args.touch:
            bridge.key(touch, RELEASE, args.deck)
    show(args, {'deck': args.deck, 'delta': args.delta, 'ms': args.ms, 'speed': speed}, 'turned')
    return 0


def cmd_tap(bridge, args):
    bridge.tap(args.x, args.y, args.hold)
    show(args, {'x': args.x, 'y': args.y, 'hold_ms': args.hold}, 'tapped')
    return 0


def cmd_op(bridge, args):
    show(args, {'result': bridge.op(args.number, args.deck, *args.args)})
    return 0


def cmd_logs(bridge, args):
    if args.output:
        fetch(bridge, args.name, args.output)
        show(args, {'file': str(args.output)}, str(args.output))
    else:
        bridge.get(args.name, sys.stdout.buffer)
    return 0


def fetch(bridge, name, target):
    """Never leaves half a file under the final name."""
    part = target.with_name(target.name + '.part')
    try:
        with part.open('wb') as f:
            size = bridge.get(name, f)
        part.replace(target)
    finally:
        part.unlink(missing_ok=True)
    return size


def report_text(r):
    lines = [f"{r['file']}: {r['seconds']:.1f} s, RMS {r['rms_dbfs']} dBFS, peak {r['peak_dbfs']} dBFS, "
             f"{len(r['repeats'])} repeats, {len(r['holes'])} holes, {len(r['clicks'])} clicks: {'OK' if r['ok'] else 'FAIL'}"]
    lines += [f"  {kind} at {x['at']:.3f} s, {x['ms']} ms" for kind in ('repeats', 'holes') for x in r[kind]]
    lines += [f'  click at {at:.3f} s' for at in r['clicks']]
    return '\n'.join(lines)


def is_sound(name):
    """Not a RECnnn.xztel, which lies beside its recording and is only fetched by name."""
    return name.upper().endswith('.WAV')


def recording_age(f):
    """Sorts recordings, the newest last. By number: the unit has no clock battery and starts every power-on in the same
    minute of 2019, so its times only tell two files of the same number, on two sticks, apart."""
    number = re.search(r'REC(\d+)\.\w+$', f['name'], re.I)
    return int(number.group(1)) if number else -1, f['modified'], f['name']


def cmd_download_rec(bridge, args):
    files = sorted(bridge.files(), key=recording_age)
    if args.list:
        show(args, files, '\n'.join(f"{f['name']}  {f['bytes']}" for f in files) or 'no recordings')
        return 0
    if args.name:
        wanted = [f for f in files if args.name.upper() in (f['name'].upper(), f['name'].upper().rsplit('/', 1)[-1])]
    else:
        sound = [f for f in files if is_sound(f['name'])]
        wanted = sound if args.all else sound[-1:]
    if not wanted:
        raise SystemExit('No such recording on the unit.' if args.name else 'No recordings on the unit.')
    names = [f['name'].rsplit('/', 1)[-1] for f in wanted]
    reports, ok = [], True
    args.output.mkdir(parents=True, exist_ok=True)
    for f, name in zip(wanted, names):
        # The same number exists on two sticks: keep them apart.
        target = args.output / (name if names.count(name) == 1 else f['name'].split(':', 1)[1].replace('/', '-'))
        fetch(bridge, f['name'], target)
        report = check_recording(target) if args.check and is_sound(name) else {'file': str(target), 'bytes': f['bytes']}
        ok = ok and report.get('ok', True)
        reports.append(report)
    show(args, reports, '\n'.join(report_text(r) if 'ok' in r else r['file'] for r in reports))
    return 0 if ok else 1


def cmd_check_rec(args):
    reports = [check_recording(p) for p in args.files]
    show(args, reports, '\n'.join(map(report_text, reports)))
    return 0 if all(r['ok'] for r in reports) else 1


def reload_log(bridge):
    """The supervisor's log, to standard error: why a reload failed."""
    with contextlib.suppress(Refused, OSError):
        log = io.BytesIO()
        bridge.get('reload-log', log)
        print(log.getvalue().decode('utf-8', 'replace'), end='', file=sys.stderr)


def cmd_ota_reload(bridge, args):
    kind = {'library': LIBRARY, 'image': IMAGE}.get(args.kind) or (IMAGE if args.file.name.startswith('autoexec') else LIBRARY)
    if kind == LIBRARY:
        head = args.file.open('rb').read(20)
        if not args.any_library and (head[:6] != b'\x7fELF\1\1' or struct.unpack_from('<HH', head, 16) != (3, 40)):
            raise SystemExit(f'{args.file} is not an ARM shared library')
    elif args.file.stat().st_size % 512:
        raise SystemExit(f'{args.file} is not an autoexec.bin: its size is not a multiple of 512')
    before = bridge.status()['pid']
    sha = bridge.upload(args.file, kind)
    try:
        number = bridge.apply(kind, sha, args.force)['reload']
    except Refused as error:
        if error.status == -10:              # the supervisor did not start
            reload_log(bridge)
        raise
    print(f'reload {number}: {args.file.name} {sha.hex()[:16]} replaces player PID {before}', file=sys.stderr)
    bridge.close()
    deadline = time.monotonic() + args.wait
    last, idle = None, 0
    while time.monotonic() < deadline:
        time.sleep(1)
        try:
            status = bridge.status()
        except (OSError, ConnectionError):
            continue                     # the player is between two lives
        last = status.get('reload') or {}
        # Builds up to 17ca62f0 say yes to a reload whose supervisor never ran: nothing runs, nothing was written.
        idle = idle + 1 if not last and not status['reload_running'] and status['pid'] == before else 0
        if idle >= 5:
            print(f'The reload never began: player PID {before} still runs and there is no supervisor. The build on the unit is '
                  'too old to reload over the network. Put the new autoexec.bin on its stick by hand once.', file=sys.stderr)
            return 1
        if last.get('id') == number and last.get('state') != 'running' and not status['reload_running']:
            show(args, {**last, 'pid_before': before, 'pid': status['pid']}, f"{last['state']}: {last['detail']} (PID {status['pid']})")
            if last['state'] != 'ok':
                reload_log(bridge)
            return 0 if last['state'] == 'ok' else 1
    print(f'No result after {args.wait} s; the last one seen: {last}. "logs reload-log" has the supervisor\'s log.', file=sys.stderr)
    return 1


def cmd_stage_stems(bridge, args):
    """Sets first, index.json last: until it is there the player sees none of them."""
    root = args.folder if (args.folder / 'index.json').is_file() else args.folder / 'XZ_STEMS'
    if not (root / 'index.json').is_file():
        raise SystemExit(f'{args.folder} has no XZ_STEMS/index.json')
    stick = args.stick
    if not stick:
        found = [s for s in bridge.sticks() if s.startswith('usb2/')]
        if len(found) != 1:
            raise SystemExit(f'say which stick with --stick; the unit has {", ".join(bridge.sticks()) or "none"}')
        stick = found[0]
    files = sorted(p for p in root.glob('[0-9a-f]*/*') if p.is_file() and not p.name.startswith('.')) + [root / 'index.json']
    total, began = sum(p.stat().st_size for p in files), time.monotonic()
    bridge.timeout = max(bridge.timeout, 120.0)      # the stick writes and reads back before the answer
    bridge.close()
    sent = there = 0
    for path in files:
        try:
            bridge.put_stem_file(f'{stick}/{path.relative_to(root).as_posix()}', path)
            sent += 1
        except Refused as error:
            if error.status != -17:
                raise
            there += 1
            if path.name == 'index.json' and sent:
                print(f'{stick} has an XZ_STEMS/index.json already. It was left alone, so the player does not know the sets just sent. '
                      'Merge the two by hand.', file=sys.stderr)
                return 1
    show(args, {'stick': stick, 'sent': sent, 'there': there, 'bytes': total},
         f'{sent} files sent to {stick}/XZ_STEMS, {there} were there, {total >> 20} MiB in {time.monotonic() - began:.0f} s. '
         'The player reads the index when it starts.')
    return 0


def cmd_self_test(bridge, args):
    """Reads only: presses nothing, changes nothing."""
    checks = []

    def check(name, run):
        try:
            detail = run()
            checks.append({'check': name, 'ok': True, 'detail': detail})
        except (Refused, OSError, ValueError, AssertionError) as error:
            checks.append({'check': name, 'ok': False, 'detail': str(error) or type(error).__name__})

    def wrong_token():
        flipped = ('A' if bridge.token[-1] != 'A' else 'B')
        bridge.close()                    # one client at a time
        with Bridge(bridge.host, bridge.token[:-1] + flipped, bridge.port, bridge.timeout) as other:
            try:
                other.status()
            except Refused as error:
                assert error.status == -13 and not error.text, error
                return 'refused'
        raise AssertionError('a wrong token was accepted')

    def picture():
        pixels = bridge.screen()
        colours = len(set(memoryview(pixels).cast('H')))
        assert colours > 1, 'the screen has a single colour'
        return f'{colours} colours'

    def session():
        class Count:
            total = 0
            def write(self, part): self.total += len(part)
        count = Count()
        bridge.get('session', count)
        assert count.total, 'session.txt is empty'
        return f'{count.total} bytes'

    def interface():
        status = bridge.status()
        assert status['interface_answers'], 'the interface thread does not take operations'
        return f"PID {status['pid']}"
    check('wrong token refused', wrong_token)
    check('interface answers', interface)
    check('key injection ready', lambda: 'guards ' + hex(bridge.op(20)[0]) if bridge.op(20)[0] & 1 else (_ for _ in ()).throw(AssertionError('the stock key guards failed')))
    check('screen', picture)
    check('session log', session)
    check('recordings', lambda: f'{len(bridge.files())} listed')
    ok = all(c['ok'] for c in checks)
    show(args, {'ok': ok, 'checks': checks}, '\n'.join(f"{'PASS' if c['ok'] else 'FAIL'}  {c['check']}: {c['detail']}" for c in checks))
    return 0 if ok else 1


def parser():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--host', default=os.environ.get('XZ_HOST'), help='address of the unit (default: $XZ_HOST)')
    p.add_argument('--port', type=int, default=PORT, help=argparse.SUPPRESS)
    p.add_argument('--token-file', type=Path, help=f'default: $XZ_DEV_TOKEN, else {token_store()}')
    p.add_argument('--json', action='store_true', help='print results as JSON')
    sub = p.add_subparsers(dest='command', required=True, metavar='COMMAND')

    def command(name, run, help, **more):
        c = sub.add_parser(name, help=help, description=help, **more)
        c.set_defaults(run=run)
        return c
    command('status', cmd_status, 'the bridge, the player and the last reload, as JSON')
    c = command('screenshot', cmd_screenshot, 'the 800 x 480 screen as PNG, or raw RGB565 for a .raw or .rgb565 file')
    c.add_argument('output', type=Path, nargs='?', default=Path('xz-screen.png'))
    c = command('press', cmd_press, 'press a button: ' + ', '.join([*DECK_KEYS, *GLOBAL_KEYS]), aliases=['button'])
    c.add_argument('button')
    c.add_argument('--deck', type=int, choices=(1, 2), help='side of the player')
    c.add_argument('--hold', type=int, default=0, metavar='MS', help='keep it down (up to 3000 ms)')
    c.add_argument('--shift', action='store_true', help='with SHIFT held')
    c.add_argument('--times', type=int, default=1)
    c.add_argument('--gap', type=int, default=150, metavar='MS', help='between two presses')
    c = command('turn', cmd_turn, 'turn the rotary selector')
    c.add_argument('steps', type=int, help='-32 to 32')
    c = command('jog', cmd_jog, 'turn a platter')
    c.add_argument('--deck', type=int, choices=(1, 2), required=True, help='side of the player')
    c.add_argument('--delta', type=int, required=True, help='counts per interface tick, negative backwards (6480 are one turn)')
    c.add_argument('--ms', type=int, default=500, help='1 to 5000')
    c.add_argument('--speed', type=float, help='platter speed the packets report; 1.0 is normal speed')
    c.add_argument('--touch', action='store_true', help='with a hand on the platter (scratch)')
    c = command('tap', cmd_tap, 'touch the screen')
    c.add_argument('x', type=int)
    c.add_argument('y', type=int)
    c.add_argument('--hold', type=int, default=80, metavar='MS')
    c = command('op', cmd_op, 'a bench operation by number (mods/bench_keys.h, mods/bench_adapter.h)')
    c.add_argument('number', type=int)
    c.add_argument('args', type=int, nargs='*')
    c.add_argument('--deck', type=int, default=4, choices=range(5), help='0 to 3 are DECK 1 to 4, 4 is global')
    c = command('logs', cmd_logs, 'print or save a log')
    c.add_argument('name', nargs='?', default='session', choices=('session', 'mods-log', 'crash-log', 'player-log', 'reload-log'))
    c.add_argument('-o', '--output', type=Path)
    c = command('download-rec', cmd_download_rec, 'download recordings: the newest one (the highest number), or by name')
    c.add_argument('name', nargs='?', help='REC001.WAV, its REC001.xztel, or the full name --list shows')
    c.add_argument('-o', '--output', type=Path, default=Path('.'), help='folder')
    c.add_argument('--list', action='store_true')
    c.add_argument('--all', action='store_true')
    c.add_argument('--check', action='store_true', help='check for dropouts, clicks and silence')
    c = command('check-rec', None, 'check recordings on this computer for dropouts, clicks and silence')
    c.add_argument('files', type=Path, nargs='+')
    c = command('ota-reload', cmd_ota_reload, 'upload libxz-mods.so (RAM only) or autoexec.bin and restart the player with it; '
                'the unit goes back to the previous one by itself when the new one does not answer')
    c.add_argument('file', type=Path)
    c.add_argument('--kind', choices=('library', 'image'), help='default: image for autoexec*, else library')
    c.add_argument('--force', action='store_true', help='also while a deck plays or MASTER REC records')
    c.add_argument('--wait', type=int, default=240, metavar='S')
    c.add_argument('--any-library', action='store_true', help=argparse.SUPPRESS)
    c = command('stage-stems', cmd_stage_stems, 'copy raw four-stem sets (a folder XZ_STEMS) to a stick in the unit; replaces nothing')
    c.add_argument('folder', type=Path)
    c.add_argument('--stick', help='usbN/<partition>; by default the one stick in USB 2')
    command('self-test', cmd_self_test, 'check the connection, the token, the screen and the logs; presses nothing')
    c = command('new-token', None, 'make a token on a dev stick (and turn the bridge on for units started from it)')
    c.add_argument('stick', type=Path)
    return p


def main(argv=None):
    p = parser()
    args = p.parse_args(argv)
    try:
        if args.command == 'new-token':
            return new_token(args)
        if args.command == 'check-rec':
            return cmd_check_rec(args)
        if not args.host:
            p.error('give --host or set XZ_HOST')
        with Bridge(args.host, read_token(args), args.port) as bridge:
            return args.run(bridge, args)
    except Refused as error:
        print('The token was not accepted.' if error.status == -13 else f'The unit refused: {error}', file=sys.stderr)
        return 1
    except ValueError as error:
        print(error, file=sys.stderr)
        return 2
    except OSError as error:
        print(f'No connection to the developer bridge on {args.host}:{args.port}: {error}. It is open only while the unit '
              'runs from a stick with VJTOOLS/dev-bridge.token, on the same network.' if args.host else error, file=sys.stderr)
        return 3


if __name__ == '__main__':
    sys.exit(main())
