#!/usr/bin/env python3
"""Repeatable one-command Hardware-in-the-Loop (HIL) test runner for XDJ-XZ over the opt-in Developer Bridge.

Built directly on tools/xz_hw_test.py (standard library only). Runs:
  1. self-test         Bridge auth refusal, interface thread, key guards, screen, session log, recordings
  2. ota-reload        Live OTA reload (when --ota-file is given) or reload supervisor health + Decks 3/4 handoff
  3. sfs-load-lock     MODERN Super Fast Track Search v2 on a playing deck with LOAD LOCK = ON (no state 7/14 wedge)
  4. qa-format-matrix  QA-FORMAT-MATRIX / 4-deck track load & synchronized live playback advancement
  5. master-rec-dsp    Live MASTER REC capture, WAV download, and DSP dropout/hole/click verification
  6. screenshot        800x480 RGB565 -> PNG screenshot capture and integrity check

Usage:
    export XZ_HOST=192.168.1.40
    python3 tools/xz_hil_suite.py
    python3 tools/xz_hil_suite.py --ota-file build/libxz-mods-development.so --force
    python3 tools/xz_hil_suite.py --out-dir /tmp/xz-hil --rec-seconds 5

Exit codes: 0 all requested checks passed, 1 one or more checks failed, 2 invalid arguments, 3 connection failure.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import sys
import time

HERE = Path(__file__).resolve().parent
HW_PATH = HERE / 'xz_hw_test.py'
_spec = importlib.util.spec_from_file_location('xz_hw_test', HW_PATH)
hw = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(hw)

REC_MAGIC = 0x52454321
UTIL_LOAD_LOCK = 0
ALL_CHECKS = (
    'self-test',
    'ota-reload',
    'sfs-load-lock',
    'qa-format-matrix',
    'master-rec-dsp',
    'screenshot',
)


def op_retry(bridge, op_num: int, deck: int = 4, *args: int, retries: int = 20, delay: float = 0.04):
    """Call bridge.op(), retrying transient -EAGAIN (-11) / -EBUSY (-16) trylock contentions."""
    last = None
    for attempt in range(retries):
        try:
            return bridge.op(op_num, deck, *args)
        except hw.Refused as err:
            last = err
            if err.status not in (-11, -16) or attempt + 1 >= retries:
                raise
            time.sleep(delay)
    raise last  # pragma: no cover


def wait_until(predicate, timeout: float, step: float = 0.08, description: str = 'condition'):
    deadline = time.monotonic() + timeout
    last_err = None
    while True:
        try:
            val = predicate()
            if val:
                return val
        except hw.Refused as err:
            last_err = err
            if err.status not in (-11, -16):
                raise
        if time.monotonic() >= deadline:
            suffix = f' ({last_err})' if last_err else ''
            raise AssertionError(f'timed out after {timeout:.1f}s waiting for {description}{suffix}')
        time.sleep(step)


def ensure_modern_track_list(bridge, min_tracks: int = 2):
    """Switch to MODERN BROWSE and ensure a track list with at least min_tracks rows is visible."""
    op_retry(bridge, 13, 4, 4, 1)  # INTERFACE = MODERN (unsaved)
    op_retry(bridge, 21, 4, 1, 0)  # BROWSE tap

    def probe_tracks():
        info = op_retry(bridge, 31, 4, 0)
        count, first_id, browse_slot, _screen = info
        if count >= min_tracks and first_id > 0 and browse_slot >= 0:
            tracks = []
            limit = min(count, 24)
            for row in range(limit):
                r = info if row == 0 else op_retry(bridge, 31, 4, row)
                tid = r[1]
                if tid > 0 and tid not in tracks:
                    tracks.append(tid)
                if len(tracks) >= 8:
                    break
            if len(tracks) >= min_tracks:
                return browse_slot + 1, tracks
        return None

    found = None
    try:
        found = wait_until(probe_tracks, timeout=1.5, step=0.1, description='MODERN browse track list')
    except AssertionError:
        pass
    if found:
        return found

    # Step through category/folder levels (e.g. USB picker -> TRACK or QA-FORMAT-MATRIX playlist) with rotary push.
    for _ in range(3):
        op_retry(bridge, 21, 4, 3, 0)  # rotary selector PUSH
        try:
            return wait_until(probe_tracks, timeout=2.0, step=0.1, description='MODERN browse track list')
        except AssertionError:
            continue
    raise AssertionError(f'no MODERN browse track list with >= {min_tracks} tracks on USB1/USB2')


def set_load_lock(bridge, locked: int) -> None:
    target = 1 if locked else 0
    op_retry(bridge, 22, 4, UTIL_LOAD_LOCK, target)
    wait_until(
        lambda: (lambda r: r[0] == 1 and r[1] == target)(op_retry(bridge, 22, 4, UTIL_LOAD_LOCK, -1)),
        timeout=3.0,
        step=0.08,
        description=f'LOAD LOCK = {"ON" if target else "OFF"}',
    )


def load_and_play_deck(bridge, deck: int, track_id: int, slot: int, seek_ms: int = 15000):
    """Load track_id onto deck 0..3 and start playback, returning (id_or_rev, elapsed_ms)."""
    cur = op_retry(bridge, 9, deck)
    prev_token = cur[0]
    if deck < 2 and prev_token == track_id:
        settled_token = track_id
    else:
        op_retry(bridge, 2, deck, track_id, slot, prev_token)
        if deck < 2:
            settled = wait_until(
                lambda: (lambda r: r if r[0] == track_id else None)(op_retry(bridge, 9, deck)),
                timeout=8.0,
                step=0.1,
                description=f'Deck {deck + 1} load track {track_id}',
            )
        else:
            settled = wait_until(
                lambda: (lambda r: r if r[1] == 1 and r[0] != prev_token else None)(op_retry(bridge, 9, deck)),
                timeout=8.0,
                step=0.1,
                description=f'Deck {deck + 1} load track {track_id}',
            )
        settled_token = settled[0]

    if seek_ms > 0:
        with contextlib.suppress(hw.Refused):
            op_retry(bridge, 3, deck, settled_token, seek_ms)
    op_retry(bridge, 1, deck, settled_token, 1)
    now_state = op_retry(bridge, 9, deck)
    return settled_token, now_state[3]


# ---------------------------------------------------------------- individual HIL checks

def check_self_test(bridge, _args) -> str:
    flipped = 'A' if bridge.token[-1] != 'A' else 'B'
    bridge.close()
    with hw.Bridge(bridge.host, bridge.token[:-1] + flipped, bridge.port, bridge.timeout) as wrong:
        try:
            wrong.status()
        except hw.Refused as err:
            assert err.status == -13 and not err.text, f'unexpected wrong-token reply: {err}'
        else:
            raise AssertionError('wrong token was accepted')

    status = bridge.status()
    assert status.get('interface_answers'), 'interface thread is not answering'
    guards = op_retry(bridge, 20, 4)[0]
    assert guards & 1, f'stock key guards bit 0 missing ({guards:#x})'
    pixels = bridge.screen()
    colours = len(set(memoryview(pixels).cast('H')))
    assert colours > 1, 'framebuffer is single-colour blank'

    class Counter:
        total = 0

        def write(self, chunk):
            self.total += len(chunk)

    cnt = Counter()
    bridge.get('session', cnt)
    assert cnt.total > 0, 'session log is empty'
    recs = bridge.files()
    return f"PID {status['pid']}, 6/6 bridge checks, {colours} colors, {len(recs)} recs"


def check_ota_reload(bridge, args) -> str:
    before = bridge.status()
    route_before = False
    with contextlib.suppress(hw.Refused):
        route_before = op_retry(bridge, 9, 2)[2] == 1

    if not args.ota_file:
        assert not before.get('reload_running'), 'an OTA reload is unexpectedly stuck running'
        last = before.get('reload')
        if last:
            assert last.get('state') == 'ok', f"last OTA reload state={last.get('state')}: {last.get('detail')}"
            handoff = ', Decks 3/4 READY' if route_before else ''
            return f"last reload #{last.get('id')} ok (PID {before['pid']}{handoff})"
        handoff = 'Decks 3/4 READY' if route_before else '2-deck'
        return f"supervisor ready, PID {before['pid']} ({handoff}; pass --ota-file for live swap)"

    ota_path = Path(args.ota_file)
    kind = hw.IMAGE if ota_path.name.startswith('autoexec') else hw.LIBRARY
    if kind == hw.LIBRARY:
        with ota_path.open('rb') as f:
            head = f.read(20)
        if head[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH', head, 16) != (3, 40):
            raise AssertionError(f'{ota_path} is not an ARM32 ET_DYN shared library')
    elif ota_path.stat().st_size % 512:
        raise AssertionError(f'{ota_path} size is not a multiple of 512 bytes')

    t0 = time.monotonic()
    pid_before = before['pid']
    sha = bridge.upload(ota_path, kind)
    number = bridge.apply(kind, sha, force=args.force)['reload']
    bridge.close()

    deadline = t0 + args.ota_wait
    idle = 0
    done_status = None
    while time.monotonic() < deadline:
        time.sleep(1.0)
        try:
            st = bridge.status()
        except (OSError, ConnectionError):
            continue
        last = st.get('reload') or {}
        idle = idle + 1 if not last and not st.get('reload_running') and st.get('pid') == pid_before else 0
        if idle >= 5:
            raise AssertionError(f'OTA reload #{number} never started (PID {pid_before} unchanged)')
        if last.get('id') == number and last.get('state') != 'running' and not st.get('reload_running'):
            done_status = st
            break

    if done_status is None:
        raise AssertionError(f'OTA reload #{number} did not finish within {args.ota_wait}s')
    last = done_status.get('reload') or {}
    assert last.get('state') == 'ok', f"OTA reload #{number} failed: {last.get('state')} ({last.get('detail')})"
    assert done_status['pid'] != pid_before, f'PID did not change across OTA reload ({pid_before})'

    wait_until(lambda: bridge.status().get('interface_answers'), timeout=20.0, step=0.25, description='post-OTA interface ready')
    handoff_note = '2-deck'
    if route_before:
        wait_until(lambda: op_retry(bridge, 9, 2)[2] == 1, timeout=25.0, step=0.3, description='Decks 3/4 READY_CH3_CH4 handoff')
        handoff_note = 'Decks 3/4 READY handoff'
    elapsed = time.monotonic() - t0
    return f"{elapsed:.1f}s, PID {pid_before} -> {done_status['pid']}, {handoff_note}"


def check_sfs_load_lock(bridge, _args) -> str:
    slot, tracks = ensure_modern_track_list(bridge, min_tracks=2)
    ll_info = op_retry(bridge, 22, 4, UTIL_LOAD_LOCK, -1)
    assert ll_info[0] == 1, 'LOAD LOCK utility state is not yet polled'
    orig_ll = ll_info[1]
    held_search = False

    try:
        set_load_lock(bridge, 0)
        start_id, e0 = load_and_play_deck(bridge, 0, tracks[0], slot, seek_ms=8000)
        time.sleep(0.35)
        e1 = op_retry(bridge, 9, 0)[3]
        assert e1 > e0, f'Deck 1 did not advance before SFS check ({e0} -> {e1} ms)'

        set_load_lock(bridge, 1)
        # Re-open MODERN BROWSE list so Super Fast Search owns a live browse order on Deck 1.
        ensure_modern_track_list(bridge, min_tracks=2)

        # Verify ordinary LOAD key on playing Deck 1 is refused by LOAD LOCK = ON.
        bridge.key(hw.DECK_KEYS['LOAD'], hw.TAP_KEY, 1)
        time.sleep(0.25)
        assert op_retry(bridge, 9, 0)[0] == start_id, 'ordinary LOAD bypassed LOAD LOCK = ON on playing Deck 1'

        sfs_before = op_retry(bridge, 31, 0, 0)
        loads_before = (sfs_before[2] >> 16) & 0xffff

        # Hold TRACK SEARCH >> (0x4212) on side 1 + turn platter forward -> SFS v2 one-shot ticket.
        bridge.key(hw.DECK_KEYS['TRACK_NEXT'], hw.PRESS, 1)
        held_search = True
        speed_bits, = struct.unpack('<i', struct.pack('<f', 1.0))
        op_retry(bridge, hw.OP_JOG, 0, 120, speed_bits, 260, 0)
        time.sleep(0.32)
        bridge.key(hw.DECK_KEYS['TRACK_NEXT'], hw.RELEASE, 1)
        held_search = False

        def sfs_landed():
            cur_id = op_retry(bridge, 9, 0)[0]
            rec = op_retry(bridge, 29, 0)
            load_state = rec[3] & 0xff
            sub_state = (rec[3] >> 8) & 0xff
            sfs_now = op_retry(bridge, 31, 0, 0)
            loads_now = (sfs_now[2] >> 16) & 0xffff
            if loads_now > loads_before and cur_id > 0 and cur_id != start_id and load_state != 7:
                return cur_id, load_state, sub_state, loads_now - loads_before
            return None

        try:
            new_id, lstate, sstate, asked = wait_until(
                sfs_landed, timeout=6.0, step=0.1, description='SFS v2 track switch under LOAD LOCK = ON'
            )
        except AssertionError:
            rec = op_retry(bridge, 29, 0)
            lstate, sstate = rec[3] & 0xff, (rec[3] >> 8) & 0xff
            raise AssertionError(f'SFS v2 did not complete load from {start_id} (stTotalWk state={lstate}/{sstate})')
        return f'track {start_id} -> {new_id}, +{asked} SFS load, state {lstate}/{sstate} (no 7/14 wedge)'
    finally:
        if held_search:
            with contextlib.suppress(Exception):
                bridge.key(hw.DECK_KEYS['TRACK_NEXT'], hw.RELEASE, 1)
        with contextlib.suppress(Exception):
            set_load_lock(bridge, orig_ll)


def check_qa_format_matrix(bridge, args) -> str:
    slot, tracks = ensure_modern_track_list(bridge, min_tracks=1)
    ll_info = op_retry(bridge, 22, 4, UTIL_LOAD_LOCK, -1)
    orig_ll = ll_info[1] if ll_info[0] else 0

    d2 = op_retry(bridge, 9, 2)
    route_up = d2[2] == 1
    if not route_up and not args.allow_2deck:
        raise AssertionError('Decks 3/4 route is down (connect 4-deck loopback cable or pass --allow-2deck)')
    decks = [0, 1, 2, 3] if route_up else [0, 1]

    try:
        set_load_lock(bridge, 0)
        tokens = {}
        for idx, d in enumerate(decks):
            tid = tracks[idx % len(tracks)]
            tok, _ = load_and_play_deck(bridge, d, tid, slot, seek_ms=15000)
            tokens[d] = (tid, tok)

        start_ms = {d: op_retry(bridge, 9, d)[3] for d in decks}
        time.sleep(0.85)
        deltas = {d: op_retry(bridge, 9, d)[3] - start_ms[d] for d in decks}
        stalled = [f'D{d + 1}({delta:+d}ms)' for d, delta in deltas.items() if delta < 350]
        assert not stalled, f'playback did not advance cleanly on {", ".join(stalled)}'
        lo, hi = min(deltas.values()), max(deltas.values())
        return f'{len(decks)}/{len(decks)} decks playing ({len(set(tracks[:len(decks)]))} tracks), +{lo}..+{hi} ms'
    finally:
        with contextlib.suppress(Exception):
            set_load_lock(bridge, orig_ll)


def check_master_rec_dsp(bridge, args) -> str:
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    rec_seconds = max(3.0, float(args.rec_seconds))

    # Ensure at least Deck 1 is playing before starting MASTER REC.
    d0 = op_retry(bridge, 9, 0)
    if d0[0] <= 0:
        slot, tracks = ensure_modern_track_list(bridge, min_tracks=1)
        load_and_play_deck(bridge, 0, tracks[0], slot, seek_ms=15000)
    else:
        with contextlib.suppress(hw.Refused):
            op_retry(bridge, 1, 0, d0[0], 1)

    rec_st = op_retry(bridge, 19, 4, 1)
    assert rec_st[0] & 1, 'MASTER REC state is unknown on this unit'
    if rec_st[0] & 2:
        # Already recording: respect stock's 2.5s minimum window and stop cleanly first.
        if rec_st[1] < 2600:
            time.sleep((2600 - rec_st[1]) / 1000.0 + 0.1)
            rec_st = op_retry(bridge, 19, 4, 1)
        op_retry(bridge, 18, 4, 1, rec_st[3], 1, REC_MAGIC)
        wait_until(lambda: (op_retry(bridge, 19, 4, 0)[0] & 2) == 0, timeout=5.0, step=0.1, description='prior REC stop')
        rec_st = op_retry(bridge, 19, 4, 1)

    assert rec_st[0] & 4, 'MASTER REC arm token was not granted'
    gen_before = rec_st[2]
    op_retry(bridge, 18, 4, 1, rec_st[3], 0, REC_MAGIC)
    wait_until(lambda: (op_retry(bridge, 19, 4, 0)[0] & 2) != 0, timeout=5.0, step=0.1, description='MASTER REC start')

    time.sleep(rec_seconds)

    stop_st = op_retry(bridge, 19, 4, 1)
    assert (stop_st[0] & 6) == 6, f'MASTER REC stopped prematurely or arm invalid ({stop_st})'
    op_retry(bridge, 18, 4, 1, stop_st[3], 1, REC_MAGIC)
    wait_until(lambda: (op_retry(bridge, 19, 4, 0)[0] & 2) == 0, timeout=6.0, step=0.1, description='MASTER REC stop')

    files = sorted([f for f in bridge.files() if hw.is_sound(f['name'])], key=hw.recording_age)
    assert files, 'no WAV recording found on USB after MASTER REC'
    newest = files[-1]
    base_name = newest['name'].rsplit('/', 1)[-1]
    wav_path = out_dir / base_name
    hw.fetch(bridge, newest['name'], wav_path)

    report = hw.check_recording(wav_path)
    if not report['ok']:
        raise AssertionError(
            f"{base_name} failed DSP check: {report['seconds']:.1f}s, RMS {report['rms_dbfs']} dBFS, "
            f"{len(report['repeats'])} repeats, {len(report['holes'])} holes, {len(report['clicks'])} clicks"
        )
    return (
        f"{base_name} ({report['seconds']:.1f}s, gen {gen_before}->{stop_st[2]}), "
        f"RMS {report['rms_dbfs']} dBFS, peak {report['peak_dbfs']} dBFS, 0 repeats/holes/clicks"
    )


def check_screenshot(bridge, args) -> str:
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    # Return screen to PLAY view so the captured screenshot shows the live decks.
    with contextlib.suppress(hw.Refused):
        st31 = op_retry(bridge, 31, 4, 0)
        if st31[3] != 0:
            bridge.key(hw.GLOBAL_KEYS['BACK'], hw.HOLD_KEY, 0, 600)
            time.sleep(0.65)
    pixels = bridge.screen()
    colours = len(set(memoryview(pixels).cast('H')))
    assert colours > 1, 'captured framebuffer has only 1 colour'
    png_bytes = hw.png(pixels)
    assert png_bytes[:8] == b'\x89PNG\r\n\x1a\n', 'invalid PNG signature'
    w, h = struct.unpack('>II', png_bytes[16:24])
    assert (w, h) == (hw.WIDTH, hw.HEIGHT), f'unexpected PNG size {w}x{h}'
    target = out_dir / 'hil-screen.png'
    target.write_bytes(png_bytes)
    digest = hashlib.sha256(pixels).hexdigest()[:12]
    return f'{target} ({w}x{h}, {colours} colors, sha256:{digest})'


CHECK_RUNNERS = [
    ('self-test', '1. Bridge Self-Test', check_self_test),
    ('ota-reload', '2. OTA Reload & 3/4 Handoff', check_ota_reload),
    ('sfs-load-lock', '3. SFS v2 (LOAD LOCK=ON Play)', check_sfs_load_lock),
    ('qa-format-matrix', '4. QA-FORMAT-MATRIX / 4-Deck', check_qa_format_matrix),
    ('master-rec-dsp', '5. MASTER REC DSP Check', check_master_rec_dsp),
    ('screenshot', '6. Screenshot Capture', check_screenshot),
]


def format_table(host: str, port: int, rows: list[dict], total_s: float) -> str:
    passed = sum(1 for r in rows if r['status'] == 'PASS')
    failed = sum(1 for r in rows if r['status'] == 'FAIL')
    skipped = sum(1 for r in rows if r['status'] == 'SKIP')
    verdict = 'PASS' if failed == 0 else 'FAIL'
    rule = '=' * 96
    thin = '-' * 96
    lines = [
        rule,
        f'XZ-MODS HARDWARE-IN-THE-LOOP (HIL) SUITE  ·  {host}:{port}',
        rule,
        f"{'CHECK':<32} {'STATUS':<8} {'TIME':>7}  DETAIL",
        thin,
    ]
    for r in rows:
        dur = f"{r['seconds']:.2f}s" if r['status'] != 'SKIP' else '   -   '
        lines.append(f"{r['title']:<32} {r['status']:<8} {dur:>7}  {r['detail']}")
    lines += [
        thin,
        f'RESULT: {verdict} ({passed} passed, {failed} failed, {skipped} skipped) in {total_s:.2f}s',
        rule,
    ]
    return '\n'.join(lines)


def run_suite(bridge, args) -> tuple[int, dict]:
    selected = set(ALL_CHECKS)
    if args.only:
        selected = {item.strip() for part in args.only for item in part.split(',') if item.strip()}
        unknown = selected - set(ALL_CHECKS)
        if unknown:
            raise ValueError(f'Unknown --only check(s): {", ".join(sorted(unknown))}. Valid: {", ".join(ALL_CHECKS)}')

    rows = []
    suite_t0 = time.monotonic()
    for key, title, fn in CHECK_RUNNERS:
        if key not in selected or (key == 'ota-reload' and args.skip_ota):
            rows.append({'id': key, 'title': title, 'status': 'SKIP', 'seconds': 0.0, 'detail': 'skipped by flag'})
            continue
        t0 = time.monotonic()
        try:
            detail = fn(bridge, args)
            rows.append({'id': key, 'title': title, 'status': 'PASS', 'seconds': round(time.monotonic() - t0, 3), 'detail': detail})
        except (hw.Refused, AssertionError, OSError, ValueError) as err:
            rows.append({
                'id': key,
                'title': title,
                'status': 'FAIL',
                'seconds': round(time.monotonic() - t0, 3),
                'detail': str(err) or type(err).__name__,
            })
    total_s = round(time.monotonic() - suite_t0, 3)
    ok = all(r['status'] != 'FAIL' for r in rows)
    report = {
        'ok': ok,
        'host': bridge.host,
        'port': bridge.port,
        'seconds': total_s,
        'checks': rows,
    }
    return (0 if ok else 1), report


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--host', default=os.environ.get('XZ_HOST'), help='XDJ-XZ IPv4 address (default: $XZ_HOST)')
    p.add_argument('--port', type=int, default=hw.PORT, help=f'Developer Bridge TCP port (default: {hw.PORT})')
    p.add_argument('--token-file', type=Path, help=f'token path (default: $XZ_DEV_TOKEN, else {hw.token_store()})')
    p.add_argument('--ota-file', type=Path, help='optional ARM32 libxz-mods-development.so or autoexec.bin for live OTA reload')
    p.add_argument('--skip-ota', action='store_true', help='skip the OTA reload stage')
    p.add_argument('--force', action='store_true', help='pass force=1 to OTA reload when decks are playing')
    p.add_argument('--ota-wait', type=int, default=240, metavar='S', help='max seconds to wait for OTA reload (default: 240)')
    p.add_argument('--rec-seconds', type=float, default=5.0, metavar='S', help='MASTER REC capture duration in seconds (>= 3.0)')
    p.add_argument('--out-dir', type=Path, default=Path('hil-artifacts'), help='directory for screenshots and downloaded WAVs')
    p.add_argument('--allow-2deck', action='store_true', help='pass 4-deck check on 2 decks when no 4-deck loopback cable is attached')
    p.add_argument('--only', action='append', metavar='CHECKS', help=f'comma-separated subset of: {", ".join(ALL_CHECKS)}')
    p.add_argument('--json', action='store_true', help='emit structured JSON output instead of the ASCII table')
    return p


def main(argv=None) -> int:
    p = build_parser()
    args = p.parse_args(argv)
    if not args.host:
        p.error('give --host or set XZ_HOST')
    try:
        token = hw.read_token(args)
        with hw.Bridge(args.host, token, args.port) as bridge:
            code, report = run_suite(bridge, args)
        if args.json:
            print(json.dumps(report, indent=2))
        else:
            print(format_table(args.host, args.port, report['checks'], report['seconds']))
        return code
    except ValueError as err:
        print(err, file=sys.stderr)
        return 2
    except hw.Refused as err:
        print('The token was not accepted.' if err.status == -13 else f'The unit refused: {err}', file=sys.stderr)
        return 1
    except OSError as err:
        print(
            f'No connection to the developer bridge on {args.host}:{args.port}: {err}. '
            'The bridge runs only when started from a USB stick with VJTOOLS/dev-bridge.token.',
            file=sys.stderr,
        )
        return 3


if __name__ == '__main__':
    sys.exit(main())
