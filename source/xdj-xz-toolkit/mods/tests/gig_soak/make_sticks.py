"""The sticks of the gig soak (tests/verify_gig_soak.py): folders shaped like real rekordbox sticks.

    python3 make_sticks.py OUT [--tracks 13000]

Every track of every export exists as a file (hard links to a few short sounds in five formats) with its own ANLZ
folder, so any row that is browsed or searched can be loaded. Some tracks carry prepared stems. Made-up names only;
deterministic. OUT/sticks.txt lists the sticks and OUT/<name>.tracks the files, for the C side.
"""
import argparse
import array
from concurrent.futures import ProcessPoolExecutor
from functools import partial
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
MODS = HERE.parents[1]
sys.path[:0] = [str(MODS / 'pdb'), str(MODS / 'tests'), str(MODS / 'audio/tests')]
import make_large_export as large  # noqa: E402
from verify_extra_stems import bundle  # noqa: E402

RATE = 44100
SECONDS = 24
BPM = 12000
# Of every hundred tracks the first STEM_SHARE are the WAV with prepared stems; then each format up to its number.
STEM_SHARE = 10
FORMATS = (('.wav', 25), ('.mp3', 65), ('.flac', 80), ('.aiff', 90), ('.m4a', 100))
NONE = 0xffffffff


def section(tag, head, body):
    """An ANLZ section: tag, header length, whole length, then the rest of the header and the content."""
    return tag + struct.pack('>II', 12 + len(head), 12 + len(head) + len(body)) + head + body


def anlz(*sections):
    body = b''.join(sections)
    return b'PMAI' + struct.pack('>II', 28, 28 + len(body)) + bytes(16) + body


def path_section(path):
    text = path.encode('utf-16-be') + b'\0\0'
    return section(b'PPTH', struct.pack('>I', len(text)), text)


def grid():
    beats = int(SECONDS * BPM / 6000)
    rows = b''.join(struct.pack('>HHI', i % 4 + 1, BPM, 100 + i * 500) for i in range(beats))
    return section(b'PQTZ', struct.pack('>III', 0, 0x80000, beats), rows)


def cue_list(kind, cues):
    """PCOB with its PCPT entries: kind 1 hot cues, 0 memory cues. cues: (hot, type 1 point or 2 loop, ms, end)."""
    rows = b''
    for hot, what, ms, end in cues:
        head = struct.pack('>IIIHH', hot, 1, 0x10000, 0xffff, 0xffff)
        body = struct.pack('>BBHII', what, 0, 1000, ms, end) + bytes(16)
        rows += b'PCPT' + struct.pack('>II', 28, 28 + len(body)) + head + body
    return section(b'PCOB', struct.pack('>IHHI', kind, 0, len(cues), NONE), rows)


def hot_cues(cues):
    """PCO2 with its coloured PCP2 entries, as test_extra_player.c writes them."""
    rows = b''
    for hot, what, ms, end, rgb in cues:
        entry = struct.pack('>IBBHII', hot, what, 0, 0, ms, end)
        entry += bytes(40 - 12 - len(entry)) + struct.pack('>IHH', 4, ord('A'), 0)
        entry += b'\1' + rgb.to_bytes(3, 'big') + bytes(4)
        rows += b'PCP2' + struct.pack('>II', 16, 12 + len(entry)) + entry
    return section(b'PCO2', struct.pack('>IHH', 1, len(cues), 0), rows)


GRID = grid()
DAT_CUES = cue_list(1, [(2, 1, 1200, NONE)]) + cue_list(0, [(0, 1, 4100, NONE), (0, 2, 8100, 10100), (0, 1, 16100, NONE)])
EXT_CUES = hot_cues([(1, 1, 100, NONE, 0x305aff), (2, 1, 4100, NONE, 0x20ff40), (3, 2, 8100, 10100, 0xff8000),
                     (8, 1, 20100, NONE, 0xff2020)])
WAVE = section(b'PWV7', struct.pack('>III', 3, SECONDS * 150, 0),
               b''.join(bytes((i % 200, i % 7 * 9, 255 - i % 50)) for i in range(SECONDS * 150)))


def sounds(out):
    """The few files every track is a link to, and the root of the one with prepared stems."""
    out.mkdir(parents=True)
    parts = []
    for role, hertz in enumerate((60, 330, 880)):
        one = array.array('h')
        for i in range(RATE):
            beat = 1.0 if role else max(0.0, 1.0 - (i % (RATE // 2)) / 9000)
            v = round(7000 * math.sin(2 * math.pi * hertz * i / RATE) * beat)
            one.extend((v, v // (role + 1)))
        parts.append(one * SECONDS)
    stem_root = out / 'stemmed'
    bundle(stem_root, parts)
    wav = stem_root / 'Contents/a/full.wav'
    shutil.copyfile(wav, out / 'sound.wav')
    ffmpeg = ['ffmpeg', '-y', '-v', 'error']
    for ext, codec in (('.mp3', ['libmp3lame', '-b:a', '256k']), ('.flac', ['flac']), ('.aiff', ['pcm_s16be']),
                       ('.m4a', ['aac', '-b:a', '192k'])):
        subprocess.run([*ffmpeg, '-i', str(wav), '-c:a', *codec, str(out / ('sound' + ext))], check=True)
    for i in range(6):
        colour = (i * 2654435 + 0x204080) & 0xffffff
        subprocess.run([*ffmpeg, '-f', 'lavfi', '-i', f'color=c=0x{colour:06x}:s=240x240', '-frames:v', '1',
                        str(out / f'cover{i}.jpg')], check=True)
    head = path_section('/Contents/analysis.wav')
    (out / 'analysis.EXT').write_bytes(anlz(head, EXT_CUES))
    (out / 'analysis.2EX').write_bytes(anlz(head, WAVE))
    return stem_root


def link(source, target, made):
    if target.parent not in made:
        target.parent.mkdir(parents=True, exist_ok=True)
        made.add(target.parent)
    if not target.exists():
        os.link(source, target)


def library(root, tracks, seed, media, stem_root):
    """One stick with an export of `tracks` tracks. Returns [(id, path, stems)]."""
    made, seen, real_row = set(), [], large.track_row

    def row(t):
        share = t['id'] * 37 % 100
        stem = share < STEM_SHARE
        ext = '.wav' if stem else next(e for e, top in FORMATS if share < top)
        t['path'] = t['path'][:-4] + ext
        t['file'] = t['file'][:-4] + ext
        t['bpm'], t['duration'] = BPM, SECONDS
        seen.append((t['id'], t['path'], stem, t['anlz']))
        return real_row(t)

    large.track_row = row
    try:
        data = large.make_shaped(tracks, seed)
    finally:
        large.track_row = real_row
    (root / 'PIONEER/rekordbox').mkdir(parents=True)
    (root / 'PIONEER/rekordbox/export.pdb').write_bytes(data)
    index = {}
    for ident, path, stem, analysis in seen:
        source = stem_root / 'Contents/a/full.wav' if stem else media / ('sound' + path[path.rindex('.'):])
        link(source, root / path[1:], made)
        folder = (root / analysis[1:]).parent
        folder.mkdir(parents=True, exist_ok=True)
        # The readers take the track's path from the DAT, so the other two can be links like the sounds.
        (folder / 'ANLZ0000.DAT').write_bytes(anlz(path_section(path), GRID, DAT_CUES))
        if stem or ident % 4 == 0:
            link(media / 'analysis.EXT', folder / 'ANLZ0000.EXT', made)
            link(media / 'analysis.2EX', folder / 'ANLZ0000.2EX', made)
        if stem:
            index[str(ident)] = {'file_path': path, 'bundle': '0123456789abcdef'}
    # The stem pages are links; the index is this stick's own (never written through a link to the shared one).
    shutil.copytree(stem_root / 'CDJMODS/stems', root / 'CDJMODS/stems', copy_function=os.link)
    (root / 'CDJMODS/index.json').write_text(json.dumps({'schema': 'overcue-index/1', 'tracks': index}))
    for a in range(large.shape(tracks)['artwork']):
        for size in ('', '_m'):
            link(media / f'cover{a % 6}.jpg', root / f'PIONEER/Artwork/{a // 1000:05d}/a{a + 1}{size}.jpg', made)
    (root / 'PIONEER REC').mkdir()
    return [(ident, path, stem) for ident, path, stem, _ in seen]


def folders(root, media):
    """A stick without a library: MODERN lists it by folder."""
    made = set()
    for i in range(240):
        ext = ('.wav', '.mp3', '.flac', '.aiff', '.m4a')[i % 5]
        link(media / ('sound' + ext), root / f'Music/Crate {i // 40}/Set {i // 8 % 5}/File {i:03d}{ext}', made)
    (root / 'PIONEER REC').mkdir()
    return []


def stick(out, media, stem_root, plan):
    name, port, letter, tracks, seed = plan
    root = out / 'store' / name
    root.mkdir(parents=True)
    listed = library(root, tracks, seed, media, stem_root) if tracks else folders(root, media)
    (root / f'.gig-{name}').touch()  # how verify_gig_soak.py knows a stick again after a run that died
    (out / f'{name}.tracks').write_text(''.join(f'{i} {int(stem)} {path}\n' for i, path, stem in listed))
    return f'{name} {port} {letter} {len(listed)}\n'


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('out', type=Path, help='new or empty folder')
    p.add_argument('--tracks', type=int, default=13000)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    media = a.out / 'media'
    stem_root = sounds(media)
    # name, port (0 USB 1, 1 USB 2), partition letter, tracks, seed. USB 1 holds the hub with three sticks.
    plan = [('a', 0, 'a', a.tracks, 1), ('b', 0, 'b', a.tracks, 2), ('c', 0, 'c', 0, 0),
            ('e', 1, 'e', max(400, a.tracks // 8), 3), ('f', 1, 'f', 500, 4)]
    # A process per stick: each patches its own copy of the export generator.
    with ProcessPoolExecutor(len(plan)) as pool:
        lines = list(pool.map(partial(stick, a.out, media, stem_root), plan))
    (a.out / 'sticks.txt').write_text(''.join(lines))
    print('sticks:', ', '.join(f'{line.split()[0]} {line.split()[3]} tracks' for line in lines))


if __name__ == '__main__':
    main()
