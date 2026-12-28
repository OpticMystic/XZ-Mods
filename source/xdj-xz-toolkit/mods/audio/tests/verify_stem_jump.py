"""A jump past the decoded stems never plays a muted stem (docs/STOCK-PARITY.md U-T4), on decks 1/2 and on decks 3/4."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import argparse
import os
import shlex
import subprocess
import tempfile
HERE = Path(__file__).resolve().parent
CASES = ('store', 'store-two', 'store-level', 'windows', 'pending', 'slew', 'previous', 'realign', 'unproven', 'paused-armed', 'fail-open')
# Decks 3/4 have a store and nothing else, and know where every sample of theirs comes from.
OWNED = ('store', 'store-two', 'store-level', 'pending', 'slew', 'paused-armed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--zig')
    parser.add_argument('--cc', default=os.environ.get('CC', 'cc'))
    parser.add_argument('--sanitizer', choices=['address', 'thread', 'none'], default='address')
    args = parser.parse_args()
    compiler = [args.zig, 'cc'] if args.zig else shlex.split(args.cc)
    flags = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation']
    if args.sanitizer != 'none':
        flags += ['-fsanitize=' + ('address,undefined' if args.sanitizer == 'address' else 'thread'), '-fno-sanitize-recover=all']
    failed = []
    with tempfile.TemporaryDirectory(prefix='xz-stem-jump-') as folder:
        binary = Path(folder) / 'stem_jump'
        subprocess.run(compiler + flags + [str(HERE / 'test_stem_jump.c'), *[str(HERE.parent / n) for n in (
            'stem_media.c', 'stem_mp3.c', 'stem_decode.c', 'vendor/miniz/miniz_tinfl.c')],
            '-pthread', '-lm', '-o', str(binary)], check=True)
        def run(case):
            return ' '.join(case), subprocess.run([str(binary), *case], timeout=240, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        with ThreadPoolExecutor(6) as pool: # one process per case
            for case, done in pool.map(run, [(case,) for case in CASES] + [(case, '34') for case in OWNED]):
                print(done.stdout, end='', flush=True)
                if done.returncode:
                    failed.append(case)
    if failed:
        raise SystemExit('FAIL stem jump cases: ' + ', '.join(failed))
    print('PASS stem jumps on decks 1/2: ' + ', '.join(CASES) + '; on decks 3/4: ' + ', '.join(OWNED))


if __name__ == '__main__':
    main()
