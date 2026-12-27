#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Two libraries opened at the same time on two threads, as two sticks are (tests/test_library_openers.c), under
ASan+UBSan and under ThreadSanitizer. Linux with gcc.

    python3 tests/verify_library_openers.py [--library FILE]   (FILE: another shell_library.c, a before measurement)
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
MODS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(MODS / 'pdb'), str(MODS / 'shell')]
from make_large_export import make_shaped  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402

p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('--library', type=Path, default=MODS / 'shell_library.c')
a = p.parse_args()
UNITS = [a.library.resolve(), *(MODS / n for n in (
    'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
    'tests/test_library_openers.c')), *(MODS / 'shell' / n for n in SHELL_SOURCES)]


def one(folder, sanitizer):
    binary = folder / ('test-' + sanitizer[:3])
    subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-pthread', '-w', '-ffunction-sections', '-fdata-sections',
                    '-fsanitize=' + sanitizer, '-fno-sanitize-recover=all', '-I' + str(MODS), *map(str, UNITS), '-Wl,--gc-sections',
                    '-lm', '-o', str(binary)], check=True)
    fixed = ['setarch', platform.machine(), '-R'] if sanitizer == 'thread' else []
    run = subprocess.run([*fixed, str(binary), str(folder / 'big.pdb'), str(folder / 'small.pdb')], capture_output=True, text=True,
                         timeout=600)
    return sanitizer, run.returncode, run.stdout + run.stderr


with tempfile.TemporaryDirectory(prefix='xz-openers-') as temporary:
    folder = Path(temporary)
    (folder / 'big.pdb').write_bytes(make_shaped(13000, 1))
    (folder / 'small.pdb').write_bytes(make_shaped(300, 2))
    with ThreadPoolExecutor(2) as pool:
        results = list(pool.map(lambda s: one(folder, s), ('address,undefined', 'thread')))
for name, code, text in results:
    lines = [line for line in text.splitlines() if line.startswith(('PASS', 'SUMMARY')) or ' playlists;' in line or 'Assertion' in line]
    print(f'--- {name}: exit {code}\n' + '\n'.join(lines[:6]))
if any(code for _, code, _ in results):
    sys.exit('FAIL library openers')
print('PASS library openers')
