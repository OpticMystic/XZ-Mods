#!/usr/bin/env python3
"""Four-stem sets (audio/RAW4.md) with a damaged page, a stick that reads wrong, and very short tracks.

    python3 mods/audio/tests/verify_stem_faults.py [--cc gcc] [--sanitizer address,undefined|thread|''] [--only PART] [--jobs 4]

One page of a 100 MB set that the stick stored wrong used to end the stems of the whole track, in the middle of a mute.
Linux host, FFmpeg.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import shlex
import shutil
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / 'tests')]
import raw4_fixture as raw4  # noqa: E402
from verify_raw4 import FLAGS, SOURCES, SUPPRESSED, noise, run, write  # noqa: E402
from verify_extra_stems import bundle as overcue_bundle, write_wav  # noqa: E402

RATE = 44100


def track(root, pcm, stems=None):
    path = root / 'Contents/a/full.wav'
    path.parent.mkdir(parents=True, exist_ok=True)
    write_wav(path, pcm)
    stems = stems or raw4.split(pcm)
    raw4.bundle(root, stems)
    write(root, pcm, stems, pcm)
    return path


def spoil(root, stem, page):
    """Other bytes in one 8 KiB block of a page, as the stick stores them now and then; sizes and tables stay."""
    file = next(root.glob(f'*S*/**/stem*-{stem}.s16le.pgz'))
    data = bytearray(file.read_bytes())
    entry = 24 + 48 * page
    offset, size = int.from_bytes(data[entry:entry + 8], 'big'), int.from_bytes(data[entry + 8:entry + 12], 'big')
    at = offset + size // 2
    data[at:at + 8192] = bytes(b ^ 0xA5 for b in data[at:at + 8192])
    file.write_bytes(data)


def make(root):
    cases = {}
    pcm = noise(1, RATE * 14)
    good = root / 'good'
    source = track(good, pcm)
    for deck in ('deck12', 'deck34'):
        cases[f'reads that fail once: {deck}'] = 'reads', source, good / 'deck.s16', good, deck
        cases[f'a stick that is gone: {deck}'] = 'pulled', source, good / 'deck.s16', good, deck
        cases[f'opened near the end: {deck}'] = 'lines-up', source, good / 'deck.s16', good, len(pcm) // 2 - 3000, deck
    cases['damaged pages, read without their SHA-256'] = 'hurry', source, good / 'deck.s16', 'files'
    for stem, page in (('drums', 9), ('bass', 0), ('inst', len(pcm) // 2 // 32768)):
        folder = root / f'damaged-{stem}'
        shutil.copytree(good, folder)
        spoil(folder, stem, page)
        for deck in ('deck12', 'deck34'):
            cases[f'damaged page {page} of {stem}: {deck}'] = ('damaged', folder / 'Contents/a/full.wav', folder / 'deck.s16', folder, stem,
                                                               page, deck)
    folder = root / 'overcue'
    three = [noise(seed, RATE * 14, 3) for seed in (5, 6, 7)]
    overcue_bundle(folder, three)
    write_deck = (folder / 'Contents/a/full.wav').read_bytes()[44:]
    (folder / 'deck.s16').write_bytes(write_deck)
    spoil(folder, 'full-mix', 15)
    cases['damaged page of an OverCue full mix'] = 'full-mix', folder / 'Contents/a/full.wav', folder / 'deck.s16', 15, 'deck12'
    for frames in (6000, RATE // 2, RATE + 1500):
        folder = root / f'short-{frames}'
        source = track(folder, noise(2, frames))
        for deck in ('deck12', 'deck34'):
            cases[f'a track of {frames} frames: {deck}'] = 'lines-up', source, folder / 'deck.s16', folder, 0, deck
    other = root / 'other'
    source = track(other, pcm, raw4.split(noise(3, RATE * 14)))
    cases['stems of another track: deck34'] = 'never', source, other / 'deck.s16', 'deck34'
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--sanitizer', default='address,undefined', help="'' for none")
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--only', help='a part of a case name')
    args = parser.parse_args()
    failed = []
    with tempfile.TemporaryDirectory(prefix='xz-stem-faults-') as name:
        root = Path(name)
        sanitize = [f'-fsanitize={args.sanitizer}', '-fno-sanitize-recover=all'] if args.sanitizer else []
        sources = [HERE / 'test_stem_faults.c' if path.name == 'test_raw4.c' else path for path in SOURCES if path.name != 'overcue_stream.c']
        build = [*shlex.split(args.cc), *FLAGS, '-O1', *sanitize, *sources, '-Wl,--wrap=fread', '-pthread', '-lm', '-o']
        run([*build, root / 'test'])
        # dr_flac's prediction wraps on damaged data (its NEON adds; arm_neon.h writes them as int): no fault, but reported.
        run([*build, root / 'test-damage', *(['-fno-sanitize=signed-integer-overflow'] if 'undefined' in args.sanitizer else [])])
        (root / 'suppressed').write_text(SUPPRESSED)
        cases = {title: case for title, case in make(root).items() if not args.only or args.only in title}
        environment = {**os.environ, 'TSAN_OPTIONS': f'suppressions={root}/suppressed'}
        prefix = ['setarch', os.uname().machine, '-R'] if args.sanitizer == 'thread' else []

        def play(title):
            try:
                return run([*prefix, root / ('test-damage' if cases[title][0] == 'hurry' else 'test'), *cases[title]], env=environment).decode()
            except SystemExit as error:
                failed.append(title)
                return f'FAIL {error}'
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for title, text in zip(cases, pool.map(play, cases)):
                print(f'{title}\n  ' + '\n  '.join(line for line in text.strip().splitlines() if not line.startswith('  log:')), flush=True)
    if failed or not cases:
        raise SystemExit(f'{len(failed)} of {len(cases)} cases failed: ' + ', '.join(failed))
    print(f'PASS {len(cases)} cases')


if __name__ == '__main__':
    main()
