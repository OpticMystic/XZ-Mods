#!/usr/bin/env python3
"""Record what stock firmware 1.26 sends to a jog display, as test vectors (offline, no device).

Runs the player's own ARM code in an emulator for a table of deck states and writes tests/jog_stock_vectors.h:
the INFO packet (setControllerDisplayData 0xf0a30), the memory cue, stored hot cue and hot cue packets
(setCuePointDisplay 0xef280, setMemoryHotCuePointDisplay 0xeed38, setCurrentHotCuePointDisplay 0xef018), the layout
bits (JogCpuCom::setJogDispMode 0x258bf4) and the lamp bits (Player::checkLedStat 0x27f074, then
JogCpuCom::assemble 0x2591e0). The states are the fields the player publishes for a stock deck (ui::tPlayerStat, as
PlayerInnards::getStat 0x28a378 fills it), so nothing between "the deck is in this state" and "these bytes" is assumed.

The firmware is Pioneer's and is not in this repository. Needs `pip install unicorn`:
    python -I tests/stock_jog_vectors.py path/to/rbp [--check]
--check compares with the committed header instead of writing it.
"""
import argparse
import hashlib
import math
from pathlib import Path
import struct
import sys

SHA256 = '6571c40b0523954d4091a4649f8200c4c615492fc37bae7f86cc89c6289510d2'  # rbp of firmware 1.26
OUT = Path(__file__).with_name('jog_stock_vectors.h')
RET, STACK, HEAP, GETTER = 0x10090000, 0x10080000, 0x10100000, 0x10180000
NONE = 0xffffffff
ORANGE, GREEN = 0xff8c00, 0x00ff00
# A deck playing at 1:05.432 of 5:00.789, 128 BPM, with everything a DJ usually has on it.
BASE = dict(state='play', pos=65432, total=300789, bpm=12800, track_bpm=12800, tempo=0, range=10, master_tempo=0, vinyl=1,
            slip=0, slip_pos=None, sync=0, master=0, grid=1, quantize=1, quantize_den=1, remain=0, auto_cue=1, touch=0,
            loop=None, reloop=0, edit=0, cue=30000, key='Fm', on_air=0, ring_flash=0, now=1000,
            hot={}, stored={}, memory=[])
CUES = dict(hot={0: (30000, 0, GREEN), 1: (61250, 0, 0xff0000), 3: (90000, 93750, ORANGE), 7: (299999, 0, 0x0000ff)},
            stored={0: (30000, 0, GREEN), 2: (75001, 76876, 0), 4: (12, 0, 0)},
            memory=[(1000, 0), (60000, 0), (120500, 124250), (299000, 0)])
LOOP = (64000, 65875)  # four beats at 128 BPM
STATES = [
    ('playing', {}),
    ('paused', dict(state='pause')),
    ('paused at the cue', dict(state='cue', pos=30000)),
    ('cue held (cue sampler)', dict(state='sampling', pos=30400)),
    ('cue and hot cue marks', dict(CUES)),
    ('marks while paused, time mode remain', dict(CUES, state='pause', remain=1)),
    ('no cue point', dict(cue=None)),
    ('four beat loop', dict(loop=LOOP, cue=64000)),
    ('half beat loop', dict(loop=(64000, 64234), cue=64000, pos=64100)),
    ('three quarter beat loop', dict(loop=(64000, 64352), cue=64000, pos=64100)),
    ('32 beat loop', dict(loop=(64000, 79000), cue=64000)),
    ('loop of no whole beats', dict(loop=(64000, 65000), cue=64000, pos=64100)),
    ('loop left, RELOOP ready', dict(loop=LOOP, reloop=1, cue=64000)),
    ('loop in adjust', dict(loop=LOOP, cue=64000, edit=1)),
    ('loop out adjust', dict(loop=LOOP, cue=64000, edit=2)),
    ('hot cue loop', dict(CUES, loop=(90000, 93750), pos=91000)),
    ('slip on', dict(slip=1)),
    ('slip loop', dict(slip=1, loop=LOOP, cue=64000, slip_pos=70000)),
    ('scratch', dict(touch=1)),
    ('scratch with slip', dict(touch=1, slip=1, slip_pos=66000)),
    ('scratch while paused', dict(state='pause', touch=1)),
    ('normal jog mode', dict(vinyl=0)),
    ('synced', dict(sync=1)),
    ('synced, beat offset', dict(sync=2)),
    ('master', dict(master=1)),
    ('master without a beat grid', dict(master=1, grid=0, quantize=0)),
    ('on air', dict(on_air=1)),
    ('on air, dark half', dict(on_air=1, now=1250)),
    ('quantize off, auto cue off', dict(quantize=0, auto_cue=0)),
    ('quantize half beat', dict(quantize_den=2)),
    ('quantize quarter beat', dict(quantize_den=4)),
    ('quantize eighth beat', dict(quantize_den=8)),
    ('quantize without a beat grid', dict(grid=0)),
    ('master tempo, wide range', dict(master_tempo=1, tempo=-1234, bpm=11220, range=16)),
    ('no bpm, no key', dict(bpm=0, track_bpm=0, grid=0, quantize=0, key='')),
    ('bpm rounds up', dict(bpm=12345, track_bpm=17496)),
    ('last 30 seconds, ring flashes', dict(pos=280000, ring_flash=1)),
    ('last 15 seconds, ring flashes', dict(pos=290000, ring_flash=1)),
    ('last 15 seconds, ring indicator off', dict(pos=290000)),
]
LAMP_TIMES = tuple(range(1000, 2000, 50))


class Player:
    """The stock player's code and data, with its state objects replaced by ours."""

    def __init__(self, image):
        import unicorn as uc
        import unicorn.arm_const as arm
        self.arm, self.r = arm, [arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2, arm.UC_ARM_REG_R3]
        self.u = u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM)
        u.mem_map(0, 0x5000000)
        u.mem_map(0x10000000, 0x200000)
        for i in range(struct.unpack_from('<H', image, 44)[0]):
            kind, off, va, _, size, _, _, _ = struct.unpack_from('<8I', image, struct.unpack_from('<I', image, 28)[0] + 32 * i)
            if kind == 1:
                u.mem_write(va, image[off:off + size])
        u.reg_write(arm.UC_ARM_REG_C1_C0_2, 0xf << 20)
        u.reg_write(arm.UC_ARM_REG_FPEXC, 0x40000000)
        self.pristine = bytes(u.mem_read(0, 0x5000000))
        self.sent, self.leds, self.now = [], {}, 0
        self.stubs = {
            0xef84: lambda a: u.mem_write(a[0], bytes([a[1] & 255]) * a[2]) if a[2] else None,            # memset
            0xf944: lambda a: u.mem_write(a[0], bytes(u.mem_read(a[1], a[2]))) if a[2] else None,         # memcpy
            0xfcbc: lambda a: int(u.mem_read(a[0], a[2]) != u.mem_read(a[1], a[2])),                       # memcmp
            0xf89c: lambda a: a[0] // a[1],                                                              # __aeabi_uidiv
            0xe99c: self.udiv64, 0xf5b4: self.sdiv64,
            0xea2c: lambda a: self.words(a[0], self.now // 1000, self.now % 1000 * 1000),                 # gettimeofday
            0xff08: self.floor,                                                                          # floor
            0x13c2b8: lambda a: self.now, 0x3387c4: self.millis,                                         # clocks
            0x25a464: lambda a: self.sent.append(bytes(u.mem_read(a[1], 64))),                            # setJogGuiData
            0x27bec8: self.led, 0x253668: self.sync_led, 0x253698: lambda a: 0,                           # LedStat writers
        }
        u.hook_add(uc.UC_HOOK_CODE, self.on_code)

    def on_code(self, u, address, _size, _):
        stub = self.stubs.get(address)
        if stub:
            value = stub([u.reg_read(x) for x in self.r])
            if isinstance(value, int):
                u.reg_write(self.r[0], value & NONE)
            u.reg_write(self.arm.UC_ARM_REG_PC, u.reg_read(self.arm.UC_ARM_REG_LR))

    def udiv64(self, a):
        self.pair((a[0] | a[1] << 32) // (a[2] | a[3] << 32))

    def sdiv64(self, a):
        self.pair((a[0] | a[1] << 32) // (a[2] | a[3] << 32))  # both callers divide a positive time

    def floor(self, a):  # soft-float arguments
        value = math.floor(struct.unpack('<d', struct.pack('<2I', a[0], a[1]))[0])
        self.pair(struct.unpack('<Q', struct.pack('<d', value))[0])

    def millis(self, _):
        self.pair(self.now)

    def pair(self, value):
        self.u.reg_write(self.r[0], value & NONE)
        self.u.reg_write(self.r[1], value >> 32 & NONE)

    def led(self, a):  # (LedStat, id, channel, state, half period ms, position)
        half, position = struct.unpack('<2I', self.u.mem_read(self.u.reg_read(self.arm.UC_ARM_REG_SP), 8))
        self.leds[a[1]] = (a[3], half, position)

    def sync_led(self, a):  # LOOP OUT follows another lamp
        self.leds[9] = (3, 0, 0, a[2])

    def words(self, address, *values):
        self.u.mem_write(address, struct.pack(f'<{len(values)}I', *(v & NONE for v in values)))

    def call(self, address, *args):
        u = self.u
        u.reg_write(self.arm.UC_ARM_REG_SP, STACK)
        u.reg_write(self.arm.UC_ARM_REG_LR, RET)
        for register, value in zip(self.r, args):
            u.reg_write(register, value & NONE)
        u.emu_start(address, RET, count=4000000)
        if u.reg_read(self.arm.UC_ARM_REG_PC) != RET:
            raise RuntimeError(f'{address:#x} did not return')
        return u.reg_read(self.r[0])

    def reset(self):
        self.u.mem_write(0x4b5000, self.pristine[0x4b5000:])
        self.u.mem_write(HEAP, bytes(0x40000))
        self.sent.clear()
        self.leds.clear()
        for address in list(self.stubs):
            if address in self.state_stubs:
                del self.stubs[address]
        self.state_stubs = set()
        self.getters = 0

    state_stubs = set()

    def getter(self, table, slot, value):
        """A virtual function that returns value: a stub at an address of its own, so no emulated code is rewritten."""
        address = GETTER + 4 * self.getters
        self.getters += 1
        self.words(table + slot, address)
        self.answer(address, value)

    def answer(self, address, value):
        self.stubs[address] = lambda _a: value
        self.state_stubs.add(address)


def set_stat(p, base, s):
    """ui::tPlayerStat of one deck."""
    looping = s['loop'] is not None and not s['reloop']
    state = {'empty': 0, 'play': 2, 'pause': 3, 'cue': 4, 'sampling': 5}[s['state']]
    beats = beat_size(s)
    # Stock rounds to a tenth here (getStat adds 5 to both).
    bpm = [v + 5 if v else NONE for v in (s['bpm'], s['track_bpm'])]
    slip = s['pos'] if s['slip_pos'] is None else s['slip_pos']
    adjusted = s['loop'][s['edit'] - 1] if s['edit'] else 0  # getLoopAdjustTime: the edge being moved
    p.words(base + 4, state, s['total'], s['pos'], adjusted, *bpm, s['bpm'] or NONE)
    p.u.mem_write(base + 32, struct.pack('<BxhHH', s['range'], s['tempo'], *beats))
    p.u.mem_write(base + 45, bytes([
        s['vinyl'] | s['master_tempo'] << 2 | 1 << 5 | (s['cue'] is not None) << 6 | looping << 7,
        (s['loop'] is not None) | s['auto_cue'] << 1 | (s['edit'] == 1) << 3 | (s['edit'] == 2) << 4 | s['touch'] << 5 |
        s['touch'] << 6 | s['quantize'] << 7,
        s['grid'] | s['master'] << 2 | bool(s['sync']) << 3 | (s['sync'] == 2) << 4]))
    p.u.mem_write(base + 60, bytes([s['slip'] << 2 | (s['slip_pos'] is not None) << 3]))
    p.words(base + 68, NONE if s['cue'] is None else s['cue'])
    # The loop status slot keeps a left loop; without one it holds the cue point and no end (backCueStandby 0x6a99c,
    # updateLoopStatus 0x69548).
    p.words(base + 540, *(s['loop'] or (NONE if s['cue'] is None else s['cue'], NONE)))
    p.words(base + 600, slip)


def beat_size(s):
    """The size of a beat loop as getAutoBeatLoop reports it, 0/0 for a loop that has none."""
    if not s['loop'] or not s['track_bpm']:
        return 0, 0
    length = s['loop'][1] - s['loop'][0]
    for top, bottom in [(n, 1) for n in (1, 2, 4, 8, 16, 32, 64, 128, 256, 512)] + [(1, n) for n in (2, 3, 4, 8, 16, 32, 64)] + [(3, 4)]:
        if abs(length - top * 6000000 / (bottom * s['track_bpm'])) <= 1:
            return top, bottom
    return 0, 0


def packed(rgb):
    return rgb << 8 | 9 if rgb else 0


def packets(p, s, deck):
    p.reset()
    bridge, watcher, stats, mixer = HEAP, HEAP + 0x1000, [HEAP + 0x2000, HEAP + 0x3000], HEAP + 0x4000
    p.words(0x1c8981c, bridge)
    p.words(bridge + 56, watcher)
    p.words(bridge + 80, mixer, HEAP + 0x5000, HEAP + 0x6000)
    p.words(watcher + 12, *stats)
    set_stat(p, stats[deck], s)
    p.words(mixer + 404, s['on_air'] << (16 if deck else 24))
    p.words(0x2247cac + 96 * deck + 5648, 18)      # a track is loaded
    p.words(0x2247cac + 96 * deck + 5684, 2)       # from USB
    grid = 0x1ad4c18
    p.words(grid + 196 * deck + 216, {1: 3, 2: 4, 4: 5, 8: 6}[s['quantize_den']] if s['quantize'] else 0)  # SetPlayInfo's code for QUANTIZE BEAT VALUE
    cues = 0x3eb0290 + 488 * deck
    for first in (40, 168, 328):
        for i in range(10 if first == 168 else 8):
            p.words(cues + first + 16 * i, 0, 0, NONE, NONE)
    for first, table in ((40, s['hot']), (328, s['stored'])):
        for i, (at, end, rgb) in table.items():
            p.words(cues + first + 16 * i, packed(rgb), 0x02000000 | bool(end) << 26, at, end or NONE)
    for i, (at, end) in enumerate(s['memory']):
        p.words(cues + 168 + 16 * i, 0, 0x02000000 | bool(end) << 26, at, end or NONE)
    p.u.mem_write(0x2249668 + 548 * deck + 2, (s['key'] + '\0').encode('utf-16le'))
    for address, value in {
            0xa947c: 0, 0xa9260: 0, 0xa904c: s['total'], 0xca2d0: s['remain'], 0xc945c: 1, 0xd98e4: 0, 0xc93c4: 8,
            0x139eec: 511, 0x13a748: 0, 0x13965c: 0, 0x13370c: 12800 if s['bpm'] else 0xffff, 0xfb8a0: 0, 0xed0c0: 0, 0xc8b44: 0, 0x1334b4: 0,
            0x139208: 0 if not s['master'] else 1 if s['grid'] else 2}.items():
        p.answer(address, value)
    p.now = s['now']
    # ON AIR's flash starts when the channel goes live; the vectors start it at 1000 ms.
    if s['on_air']:
        p.words(0x1ad4c30 + 4 * deck, 1000)
    out = []
    for code in (0xf0a30, 0xef280, 0xeed38, 0xef018):
        p.call(code, deck)
        out.append(p.sent.pop())
        assert not p.sent
    return out


def light(p, s, deck):
    """The deck's player object and a LedStat, ready for Player::checkLedStat."""
    p.reset()
    player, stat = HEAP, HEAP + 0x8000
    channel = deck + 1
    settings, table = HEAP + 0x20000, HEAP + 0x20100
    for slot, value in ((8, 0), (20, 0), (36, s['ring_flash']), (92, 1), (32, 0), (40, 1), (44, 1)):
        p.getter(table, slot, value)
    p.words(settings, table)
    p.words(0x1c89a70, settings, settings)
    set_stat(p, player + 476, s)
    p.words(player + 476, HEAP + 0x20300)
    p.getter(HEAP + 0x20300, 8, {'empty': 0, 'play': 2, 'pause': 3, 'cue': 4, 'sampling': 5}[s['state']])  # getMode
    p.u.mem_write(player + 38, bytes([channel]))
    p.words(player + 1176, HEAP + 0x7000)
    p.words(0x1c8a370, 20, 20)  # the start-up check of the jog LCD version is over
    p.words(player + 316, HEAP + 0x7100)
    for address in (0x27ec9c, 0x286bc8, 0x287344, 0x2879cc, 0x287d9c, 0x2b13f4):
        p.answer(address, 0)
    p.words(stat + 12, HEAP + 0x8100)
    p.words(stat + 20, HEAP + 0xa000)
    p.u.mem_write(stat + 18, struct.pack('<H', 3))
    return player, stat


def lamps(p, s, deck):
    """Frame bytes 4 (bits 0-2) and 5 (bits 0-3) as one byte, from the deck's lamp code through the frame assembler."""
    player, stat = light(p, s, deck)
    com, channel = HEAP + 0x10000, deck + 1
    p.now = 1000
    p.call(0x27f074, player, stat)
    leds = dict(p.leds)
    if s['edit'] == 0 and s['loop'] and not s['reloop']:
        leds[9] = leds[8]  # setSyncState: LOOP OUT follows LOOP IN
    # The records as LedStat holds them: row = id, one column a channel, 1-based.
    for n, (ident, value) in enumerate(sorted(leds.items()), 1):
        state, half, position = value[:3]
        p.words(HEAP + 0x8100 + 44 * (n - 1), ident, channel, 0, 0, state, 1, 0, half, 1000, position)
        p.u.mem_write(HEAP + 0xa000 + 2 * (3 * ident + deck), struct.pack('<H', n))
    p.words(com + 576, stat - 48)
    p.words(com + 100, channel)
    for address, value in {0x2964f8: com + 0x800, 0x29650c: com + 0x900, 0x2965e8: com + 0xa00, 0x271d54: 0, 0x271d64: 0,
                           0x26fa3c: 0, 0x259138: 0, 0x258bf4: 0, 0x26fc54: 0, 0x258b00: 0}.items():
        p.answer(address, value)
    p.words(com + 0xa00, com + 0xb00)
    p.getter(com + 0xb00, 8, player + 476)  # getStat
    out = []
    for now in LAMP_TIMES:
        p.now = now
        p.u.mem_write(com + 0x104, bytes(148))
        p.call(0x2591e0, com)
        f = bytes(p.u.mem_read(com + 0x104, 148))
        # The needle fields: off and 0, except while SEARCH scans. The display turns the needle from INFO's time.
        assert (f[0], f[3] & 2, f[0x5d], f[0x5e]) == (0, 0, 0x7f, 0x7f)
        out.append((f[4] & 7) << 4 | f[5] & 15)
    return bytes(out)


def needle(p):
    """Stock's needle while SEARCH scans: (ms, position, signed speed in tenths, frame byte 0 or 255 for off)."""
    player, stat = light(p, BASE, 0)
    out, now, at = [], 5000, 65432
    for count, step, speed, sign in ((2, 33, 0, 1), (12, 33, 40, 1), (3, 33, 0, 1), (8, 33, 40, -1), (6, 20, 80, -1), (5, 20, 60, -1),
                                     (4, 33, 40, -1), (2, 33, 0, 1), (9, 100, 80, 1), (1, 33, 0, 1), (4, 40, 5, 1), (4, 40, 10, 1),
                                     (4, 40, 20, 1), (4, 40, 30, 1)):
        for _ in range(count):
            now += step
            at += sign * step * speed // 10 if speed else step
            p.words(player + 476 + 12, at)
            p.u.mem_write(player + 476 + 57, struct.pack('<BH', bool(speed) | (sign > 0 and speed > 0) << 1, speed))
            p.now = now
            p.call(0x27f074, player, stat)
            state, _, position = p.leds[26][:3]
            assert state == 1 and (position == NONE) == (not speed)
            out.append((now, at, sign * speed, position & 0xff))
    return out


def layouts(p):
    """UTILITY JOG DISPLAY MODE (AUTO, INFO, SIMPLE, ARTWORK) to frame byte 7 bits 4-5, without and with stock's keyboard."""
    result = []
    for setting in range(4):
        for keyboard in (0, 1):
            p.reset()
            settings, table, browse = HEAP, HEAP + 0x100, HEAP + 0x200
            p.words(settings, table)
            p.getter(table, 8, setting)
            p.words(0x1c89a74, settings)
            p.words(0x10ea6f0, browse)
            p.words(0x224e5f4, 0)
            p.words(0x224e5f4 + 116, keyboard)
            p.call(0xca6f8)
            result.append(p.call(0x258bf4))
    return result


def cue_init(table):
    return ''.join(f'[{i}]={{1,{at},0x{rgb:06x},{end}}},' for i, (at, end, rgb) in table.items())


def deck_init(s):
    known = ['BPM'] * bool(s['bpm']) + ['KEY'] * bool(s['key']) + ['CUE'] * (s['cue'] is not None) + ['GRID'] * s['grid']
    loop = s['loop'] or (0, 0)
    touch_playing = s['touch'] and s['state'] == 'play'
    fields = dict(
        known='|'.join(['STOCK_JOG_KNOWN'] + [f'XZ_EXTRA_KNOWN(XZ_EXTRA_F_{k})' for k in known]), loaded=1, source=1, elapsed_ms=s['pos'], total_ms=s['total'],
        playing=int(s['state'] in ('play', 'sampling') and not s['touch']), held_playing=int(touch_playing), platter_contact=s['touch'],
        cue_play=int(s['state'] == 'sampling'), bpm_x100=s['bpm'], track_bpm_x100=s['track_bpm'], tempo_x100=s['tempo'],
        tempo_range=s['range'], master_tempo=s['master_tempo'], vinyl=s['vinyl'], quantize=s['quantize'],
        quantize_den=s['quantize_den'], remain=s['remain'], auto_cue=s['auto_cue'], slip=s['slip'],
        slip_active=int(s['slip_pos'] is not None), slip_ms=s['slip_pos'] or 0, cue_ms=0 if s['cue'] is None else s['cue'])
    text = ','.join(f'.{k}={v}' for k, v in fields.items())
    text += f',.key="{s["key"]}",.sync={{.requested={int(bool(s["sync"]))},.locked={int(s["sync"] == 1)},.offset={int(s["sync"] == 2)}}}'
    text += f',.loop={{.active={int(bool(s["loop"]) and not s["reloop"])},.in_ms={loop[0]},.out_ms={loop[1]},.stored={int(bool(s["loop"]))},.edit={s["edit"]}}}'
    for name in ('hot', 'stored'):
        if s[name]:
            text += f',.{name}_cue={{{cue_init(s[name])}}}'
    if s['memory']:
        text += ',.memory_cue={' + ''.join(f'{{1,{at},0,{end}}},' for at, end in s['memory']) + f'}},.memory_count={len(s["memory"])}'
    return '{' + text + '}'


def quoted(data):
    return '"' + ''.join(f'\\x{b:02x}' for b in data.rstrip(b'\0')) + '"'


def header(p):
    empty = lamps(p, {**BASE, 'state': 'empty', 'cue': None, 'grid': 0, 'pos': 0, 'total': 0}, 0)
    assert len(set(empty)) == 1
    text = ['/* Generated by tests/stock_jog_vectors.py from the stock player of firmware 1.26. Do not edit. */',
            f'#define STOCK_JOG_LAMP_TIMES {len(LAMP_TIMES)}u', f'#define STOCK_JOG_LAMP_FIRST {LAMP_TIMES[0]}u',
            f'#define STOCK_JOG_LAMP_STEP {LAMP_TIMES[1] - LAMP_TIMES[0]}u',
            '/* Layout bits for JOG DISPLAY MODE AUTO, INFO, SIMPLE, ARTWORK: {no keyboard, stock\'s keyboard open}. */',
            'static const uint8_t stock_jog_layout[4][2]={' + ','.join('{%d,%d}' % pair for pair in zip(*[iter(layouts(p))] * 2)) + '};',
            '/* No track in the deck, VINYL on: the lamp byte described below. */',
            f'#define STOCK_JOG_EMPTY_LAMP 0x{empty[0]:02x}u',
            '/* The needle while SEARCH scans: ms, position, signed speed in tenths, frame byte 0 (255: off, frame byte 3 bit 1 clear). */',
            'static const struct { uint32_t now,position; int16_t scan; uint8_t at; } stock_jog_needle[]={' +
            ','.join('{%d,%d,%d,%d}' % row for row in needle(p)) + '};',
            '/* packet: INFO, memory cues, stored hot cues, hot cues. lamp, from 1000 ms on: frame byte 4 bits 0-2 (JOG RING, VINYL, SLIP)',
            '   in the high half, byte 5 bits 0-3 (PLAY, CUE, LOOP IN, LOOP OUT) in the low one. */',
            '#define STOCK_JOG_KNOWN (' + '|'.join(f'XZ_EXTRA_KNOWN(XZ_EXTRA_F_{k})' for k in
                                            ('HOT_CUES', 'MEMORY_CUES', 'QUANTIZE', 'TIME_MODE', 'VINYL', 'MASTER_TEMPO')) + ')',
            'struct stock_jog_vector { const char *name; struct xz_extra_deck deck; uint8_t master,on_air,ring_flash,no_cue; uint32_t now;',
            ' uint8_t packet[4][64],lamp[STOCK_JOG_LAMP_TIMES]; };',
            'static const struct stock_jog_vector stock_jog_vector[]={']
    for name, change in STATES:
        s = {**BASE, **change}
        first, second = packets(p, s, 0), packets(p, s, 1)
        for a, b in zip(first, second):  # the second deck differs in its address alone
            assert a[1:] == b[1:] and (a[0] >> 4, b[0] >> 4) == (1, 2), name
        light = lamps(p, s, 0)
        assert light == lamps(p, s, 1), name
        text.append(f' {{"{name}",{deck_init(s)},')
        text.append(f'  {s["master"]},{s["on_air"]},{s["ring_flash"]},{int(s["cue"] is None)},{s["now"]},{{')
        text.append(',\n'.join('  ' + quoted(x) for x in first) + '},')
        text.append('  ' + quoted(light) + '},')
    return '\n'.join(text + ['};', ''])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('rbp', type=Path)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    image = args.rbp.read_bytes()
    if hashlib.sha256(image).hexdigest() != SHA256:
        raise SystemExit('not the player of firmware 1.26')
    text = header(Player(image))
    if args.check:
        if text != OUT.read_text():
            raise SystemExit('tests/jog_stock_vectors.h differs from the firmware')
        print(f'PASS {len(STATES)} stock jog states match the committed vectors')
        return
    OUT.write_text(text)
    print(f'wrote {len(STATES)} states to {OUT}')


if __name__ == '__main__':
    sys.exit(main())
