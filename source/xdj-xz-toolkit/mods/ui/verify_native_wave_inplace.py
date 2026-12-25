"""Stem rows on the unthemed CLASSIC waveform surface are laid out in place: the real compositor (native_wave.c,
wave_viewport.c) against the route through the scratch, pixel for pixel, with ASan/UBSan.

  python verify_native_wave_inplace.py [--zig ZIG]
gcc with both sanitizers, or zig cc with the undefined-behaviour sanitizer when --zig is given."""
from pathlib import Path
import argparse
import subprocess
import tempfile
from ui_sources import UI_SOURCES

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='xz-wave-inplace-') as folder:
    binary = Path(folder) / 'inplace.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                    '-Werror', '-Wno-misleading-indentation', str(here / 'test_native_wave_inplace.c'), *(str(here / name) for name in UI_SOURCES),
                    *(str(here / name) for name in ('native_wave.c', 'wave_viewport.c', 'layered_wave.c')),
                    '-lm', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
