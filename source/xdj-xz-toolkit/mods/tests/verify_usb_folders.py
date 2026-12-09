# SPDX-License-Identifier: MIT
"""A USB stick without a rekordbox library in MODERN, through the real folder walk, runtime scanner, library openers and
library (tests/test_usb_folders.c): no library, analysis by path, a library MODERN cannot read, a 10,005-file folder, a
stick pulled half way through its walk, odd names, 8 folder levels, the loads of decks 1-4. ASan/UBSan, then TSan. The
sticks are made by the test on WSL's own file system (inotify and many small files on /mnt/c are slow); no device contact.

    python mods/tests/verify_usb_folders.py --out DIR"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
root = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
out = a.out.resolve()
if out.exists():
    shutil.rmtree(out)
out.mkdir(parents=True)


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []


def run(label, command, timeout=900):
    result = subprocess.run(prefix + command, capture_output=True, timeout=timeout)
    if result.returncode:
        print(label, (result.stdout + result.stderr).decode(errors='replace')[-6000:])
        raise SystemExit(result.returncode)
    return result


sys.path.insert(0, str(root / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402
# usb_folders.c is included by the test itself (its folder reads can be slowed down there).
units = ['tests/test_usb_folders.c', 'shell_runtime_core.c', 'shell_library.c', 'usb_file_info.c', 'shell_playlists.c',
         'shell_mysettings.c', 'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'pdb/pdb.c', 'onelib/onelib.c',
         'onelib/onelib_crypto.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'plus_rows.c']
units += [str((root / 'shell' / name).relative_to(root)) for name in SHELL_SOURCES]
flags = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections',
         '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation']
asan = flags + ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
objects = [out / ('unit-' + str(i) + '.o') for i in range(len(units))]
with ThreadPoolExecutor(max_workers=4) as pool:
    list(pool.map(lambda i: run('compile ' + units[i], ['gcc', *asan, '-c', linux(root / units[i]), '-o', linux(objects[i])]),
                  range(len(units))))
binary = out / 'test-usb-folders'
run('build', ['gcc', *asan, '-Wl,--gc-sections', *map(linux, objects), '-pthread', '-lm', '-o', linux(binary)])
# The sticks on WSL's own file system, removed afterwards.
script = 't=$(mktemp -d "${HOME:-/tmp}/xz-usb-folders-XXXXXX") && "$1" "$t"; rc=$?; rm -rf "$t"; exit $rc'
print(run('run', ['bash', '-c', script, 'x', linux(binary)]).stdout.decode(), end='')
tsan = flags + ['-fsanitize=thread']
tbinary = out / 'test-usb-folders-tsan'
run('build-tsan', ['gcc', *tsan, '-Wl,--gc-sections', *map(linux, [root / u for u in units]), '-pthread', '-lm', '-o', linux(tbinary)])
print(run('run-tsan', ['bash', '-c', script.replace('"$1" "$t"', 'setarch x86_64 -R "$1" "$t"'), 'x', linux(tbinary)]).stdout.decode(), end='')
print('PASS TSan: no data race between the worker, the openers and the folder walk')
