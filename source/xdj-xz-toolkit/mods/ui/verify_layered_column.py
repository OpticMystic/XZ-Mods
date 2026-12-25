"""xz_layered_column's layer runs draw the pixels of the per-pixel form they replaced: the real layered_wave.c
against that form, pixel for pixel, with ASan/UBSan.

  python verify_layered_column.py [--zig ZIG]
gcc with both sanitizers, or zig cc with the undefined-behaviour sanitizer when --zig is given."""
from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='xz-layered-column-') as folder:
    binary = Path(folder) / 'column.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-O2', '-g',
                    '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
                    str(here / 'test_layered_column.c'), str(here / 'layered_wave.c'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
