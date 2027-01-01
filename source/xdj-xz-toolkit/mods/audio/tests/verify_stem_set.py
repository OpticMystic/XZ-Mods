#!/usr/bin/env python3
"""A long simulated set with four-stem tracks on four decks: many loads, jumps, mutes, unloads and stick stops, with every
sample checked and memory, pool pages, threads and open files the same after every round (test_stem_set.c).

    python3 mods/audio/tests/verify_stem_set.py [--seconds 40] [--sanitizer address|thread|''] [--seed 1] [--fixtures DIR]

The store is made small (floors of two segments in a pool of fourteen), so parts come and go all the time. Linux host, FFmpeg.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / 'tests')]
import raw4_fixture as raw4  # noqa: E402
from verify_extra_stems import write_wav  # noqa: E402
from verify_raw4 import noise, write  # noqa: E402
from verify_stem_load import SUPPRESSED, build  # noqa: E402


def make(root):
    second = noise(8, 44100 * 10)
    for number, seconds in enumerate((50, 40, 60, 0.4, 5)):
        pcm = second[:0]
        while len(pcm) < int(44100 * seconds) * 2:
            turn = (len(pcm) // len(second) + number * 7) * 2 * 977
            pcm.extend(second[turn:] + second[:turn])
        pcm = pcm[:int(44100 * seconds) * 2]
        source = root / f'Contents/a/track{number}.wav'
        source.parent.mkdir(parents=True, exist_ok=True)
        write_wav(source, pcm)
        stems = raw4.split(pcm)
        raw4.bundle(root, stems, name=source.name, number=str(number + 1), folder=f'{number:016x}')
        folder = root / f'pcm/{number}'
        folder.mkdir(parents=True)
        write(folder, pcm, stems, pcm)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--sanitizer', default='address', choices=['address', 'thread', ''])
    parser.add_argument('--seconds', type=int, default=40)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--fixtures', type=Path, help='keep the generated tracks and sets here, and use them again')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-stem-set-') as name:
        root = Path(name)
        usb = args.fixtures or root / 'usb'
        if not (usb / 'XZ_STEMS/index.json').exists():
            make(usb)
        flags = {'address': ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'], 'thread': ['-O1', '-fsanitize=thread'],
                 '': ['-O2']}[args.sanitizer]
        build(args.cc, HERE.parents[1], 'test_stem_set.c', root / 'test', [*flags, '-DXZ_OC_FLAT_FLOOR=2u'])
        (root / 'suppressed').write_text(SUPPRESSED)
        environment = {**os.environ, 'XZ_MODS_STEM_POOL_EXTENTS': '14', 'TSAN_OPTIONS': f'suppressions={root}/suppressed'}
        prefix = ['setarch', os.uname().machine, '-R'] if args.sanitizer == 'thread' else []
        raise SystemExit(subprocess.run([*prefix, str(root / 'test'), str(usb), str(args.seconds), str(args.seed)], env=environment,
                                        timeout=args.seconds * 4 + 120).returncode)


if __name__ == '__main__':
    main()
