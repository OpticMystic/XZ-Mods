#!/usr/bin/env python3
"""After a jump the stems come back sooner: what a deck builds first, and which deck (audio/overcue_stream.c).

    python3 mods/audio/tests/verify_stem_jumps.py [--cc gcc] [--sanitizer address,undefined|thread|'']
    python3 mods/audio/tests/verify_stem_jumps.py --bench 40 4.5:deck12:/usb/Contents/A.flac 4.5:deck34:/usb/Contents/B.wav

--only runs some of them (aim, turns, behind, chase, first, cues, modest, check, ask, leave, keep, room, near, gone, late, stuck, deaf, extent, quick, wait).
--bench plays up to four tracks that have a set, each jumping every so many seconds, over a model of the unit: a stick
of STICK_MBS (10) megabytes a second for all, and PAGE_MS (12) for a stem page on one of two cores. A model, not a
measurement on the unit: there, four decks that jumped together were like PAGE_MS=65. Linux host, FFmpeg.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / 'tests')]
import raw4_fixture as raw4  # noqa: E402
from verify_raw4 import FLAGS, SOURCES, SUPPRESSED, noise, run  # noqa: E402
from verify_extra_stems import write_wav  # noqa: E402


def build(cc, sanitizer, output):
    """The test includes overcue_stream.c to look into the store."""
    sanitize = [f'-fsanitize={sanitizer}', '-fno-sanitize-recover=all'] if sanitizer else []
    sources = [HERE / 'test_stem_jumps.c' if path.name == 'test_raw4.c' else path for path in SOURCES if path.name != 'overcue_stream.c']
    run([*shlex.split(cc), *FLAGS, '-O1', *sanitize, *sources, '-Wl,--wrap=fread,--wrap=posix_fadvise64,--wrap=pread64,--wrap=drflac_open_memory', '-pthread', '-lm', '-o', output])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--sanitizer', default='address,undefined', help="'' for none")
    parser.add_argument('--only', nargs='+', metavar='PART')
    parser.add_argument('--bench', nargs='+', metavar='ARGUMENT', help='SECONDS EVERY_S:deck12|deck34:TRACK...')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-stem-jumps-') as name:
        root = Path(name)
        build(args.cc, '' if args.bench else args.sanitizer, root / 'test')
        if args.bench:
            raise SystemExit(subprocess.run([root / 'test', 'bench', *args.bench]).returncode)
        second = noise(8, 44100 * 10)
        pcm = second[:0]
        for turn in range(10):  # 100 s, each ten seconds unlike the others, cheaply
            pcm.extend(second[turn * 2 * 977:] + second[:turn * 2 * 977])
        source = root / 'usb/Contents/a/full.wav'
        source.parent.mkdir(parents=True)
        write_wav(source, pcm)
        raw4.bundle(root / 'usb', raw4.split(pcm))
        (root / 'suppressed').write_text(SUPPRESSED)
        prefix = ['setarch', os.uname().machine, '-R'] if args.sanitizer == 'thread' else []
        environment = {**os.environ, 'TSAN_OPTIONS': f'suppressions={root}/suppressed'}
        # Side by side: each has its own two cores and stick, which are waits and not work.
        # The tracks need twelve extents each; a stem page is as slow as on a unit whose cores have other work.
        parts = {'aim': {}, 'turns': {'XZ_MODS_STEM_POOL_EXTENTS': '20', 'PAGE_MS': '90'}, 'behind': {'PAGE_MS': '50'},
                 'chase': {'XZ_MODS_STEM_POOL_EXTENTS': '32', 'PAGE_MS': '110'}, 'first': {'XZ_MODS_STEM_POOL_EXTENTS': '16', 'PAGE_MS': '130'},
                 'cues': {'XZ_MODS_STEM_POOL_EXTENTS': '20', 'PAGE_MS': '80'}, 'modest': {'PAGE_MS': '60'},
                 'check': {'XZ_MODS_STEM_POOL_EXTENTS': '8'}, 'ask': {'XZ_MODS_STEM_POOL_EXTENTS': '8', 'PAGE_MS': '30'},
                 'leave': {'XZ_MODS_STEM_POOL_EXTENTS': '8', 'PAGE_MS': '60'}, 'keep': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20'}, 'room': {}, 'extent': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20'}, 'deaf': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20'}, 'stuck': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20', 'STICK_MBS': '2'}, 'late': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20'}, 'gone': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '20'}, 'near': {'XZ_MODS_STEM_POOL_EXTENTS': '8', 'PAGE_MS': '20'}, 'quick': {'XZ_MODS_STEM_POOL_EXTENTS': '10', 'PAGE_MS': '110'},
                 'wait': {'XZ_MODS_STEM_POOL_EXTENTS': '8', 'PAGE_MS': '20', 'STICK_MBS': '2'}}
        parts = {name: extra for name, extra in parts.items() if not args.only or name in args.only}
        with ThreadPoolExecutor(4) as pool:
            results = [pool.submit(run, [*prefix, root / 'test', name, source], env={**environment, **extra}) for name, extra in parts.items()]
            for result in results:
                print(result.result().decode(), end='')


if __name__ == '__main__':
    main()
