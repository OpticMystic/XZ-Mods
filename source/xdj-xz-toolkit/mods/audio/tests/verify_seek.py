"""Deterministic real-mixer seek starvation and absolute loop-window regressions."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import tempfile
HERE = Path(__file__).resolve().parent

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--zig')
    parser.add_argument('--cc', default=os.environ.get('CC', 'cc'))
    parser.add_argument('--sanitizer', choices=['address', 'thread'])
    args = parser.parse_args()
    compiler = [args.zig, 'cc'] if args.zig else shlex.split(args.cc)
    flags = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation']
    if args.sanitizer:
        flags += ['-fsanitize=' + ('address,undefined' if args.sanitizer == 'address' else 'thread'), '-fno-sanitize-recover=all']
    with tempfile.TemporaryDirectory(prefix='xz-seek-') as folder:
        binary = Path(folder) / 'seek.exe'
        subprocess.run(compiler + flags + [str(HERE/'test_overcue_seek.c'), *[str(HERE.parent / n) for n in ('stem_media.c', 'stem_mp3.c', 'stem_decode.c', 'vendor/miniz/miniz_tinfl.c')], '-pthread', '-lm', '-o', str(binary)], check=True)
        for case in ('A', 'B', 'overlap-B', 'worker-B', 'reverse', 'policy'):
            subprocess.run([str(binary), case], check=True, timeout=30)

if __name__ == '__main__':
    main()
