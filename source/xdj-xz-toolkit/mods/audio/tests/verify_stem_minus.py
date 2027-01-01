#!/usr/bin/env python3
"""A mute played as the track less the muted stem while the other three are not decoded (audio/overcue_flat.h, xz_oc_need).

    python3 mods/audio/tests/verify_stem_minus.py [--cc gcc] [--rounds 20000]

A deck with one stem muted then needs one stem decoded instead of four. A muted stem must never be heard for it: not when its
page is damaged, not past the end, not before the place of the stems is sure. Broken copies of the code have to fail.
Linux host, FFmpeg.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
MODS = HERE.parents[1]
sys.path[:0] = [str(HERE), str(MODS / 'tests')]
import raw4_fixture as raw4  # noqa: E402
from verify_raw4 import FLAGS, SOURCES, encode, noise, run, samples  # noqa: E402

BROKEN = {  # what is wrong with the copy: file, text, instead
    'a damaged muted stem stays in the track': ('overcue_flat.h', '(ready & need->minus) == need->minus && !(ready >> 4 & need->below)', '(ready & need->minus) == need->minus'),
    'past the stems the track comes back whole': ('overcue_stream.c', 'value=native*share[0]+', 'value=native*now.source+'),
    'the sum is not used where it is there': ('overcue_flat.h', '(need->sum && (ready & need->sum) == need->sum) || ', ''),
    'the others are built first': ('overcue_flat.h', '    if (f->need.minus) {\r\n        const uint32_t some', '    if (0) {\r\n        const uint32_t some'),
    'a stem that is missing counts as there': ('overcue_flat.h', '(ready & need->minus) == need->minus &&', '(ready & need->minus) &&'),
}


def build(cc, audio, output, *flags):
    sources = [audio / 'tests/test_stem_minus.c' if path.name == 'test_raw4.c' else audio / path.relative_to(HERE.parent)
               for path in SOURCES if path.name != 'overcue_stream.c']
    run([*shlex.split(cc), *FLAGS, '-O1', *flags, *sources, '-pthread', '-lm', '-o', output])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--rounds', type=int, default=20000)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-stem-minus-') as name, concurrent.futures.ThreadPoolExecutor(5) as pool:
        root = Path(name)
        build(args.cc, HERE.parent, root / 'test', '-fsanitize=address,undefined', '-fno-sanitize-recover=all')
        for job in [pool.submit(run, [root / 'test', *rest]) for rest in (['order'], *(['run', seed, args.rounds] for seed in (1, 2, 3, 4)))]:
            print(job.result().decode(), end='')

        def broken(item):
            number, (title, (file, text, instead)) = item
            copy = root / f'broken-{number}'
            shutil.copytree(MODS, copy, ignore=shutil.ignore_patterns('.build', '__pycache__', 'shell', 'ui', 'sdk', 'integration'))
            path = copy / 'audio' / file
            old = path.read_bytes().decode()
            assert old.count(text) >= 1, (title, file)
            path.write_bytes(old.replace(text, instead).encode())
            build(args.cc, copy / 'audio', copy / 'test')
            caught = [mode for mode in (['order'], ['run', 1, args.rounds], ['run', 2, args.rounds])
                      if subprocess.run([copy / 'test', *map(str, mode)], capture_output=True).returncode]
            assert caught, title
            return f'PASS caught: {title}'
        for text in pool.map(broken, enumerate(BROKEN.items())):
            print(text)
        # When the player may do it: a lossless track at once, a lossy one on decks 1/2 only after the playing deck's check.
        pcm = noise(1, 44100 * 12)
        for title, file, codec in (('FLAC', 'full.flac', ['-c:a', 'flac']), ('MP3', 'full.mp3', ['-c:a', 'libmp3lame', '-b:a', '320k', '-write_xing', '0', '-id3v2_version', '0'])):
            folder = root / title
            source = encode(folder, file, pcm, *codec)
            full = samples(run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-i', source, '-f', 's16le', 'pipe:1'])) if title == 'MP3' else pcm
            raw4.bundle(folder, raw4.split(full), name=file)
            for deck in ('deck12', 'deck34'):
                print(f'{title}: ' + run([root / 'test', 'sure', source, deck, 'no' if title == 'MP3' and deck == 'deck12' else 'yes']).decode(), end='')
            print(f'{title}: ' + run([root / 'test', 'sure', source, 'deck12', 'no', 'converted']).decode(), end='')  # as a 48 kHz track on decks 1/2


if __name__ == '__main__':
    main()
