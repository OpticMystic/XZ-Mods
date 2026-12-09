# SPDX-License-Identifier: MIT
"""Device Library Plus in MODERN through the real runtime scanner and library openers (tests/test_usb_plus.c): the
four stick cases (Device Library only, both the same, both different, Plus only), a Plus file that does not unlock,
a rewritten export, removal during the Plus check, and the deck 1/2 refusal and deck 3/4 resolve of a Plus-only
track. ASan/UBSan, then TSan. Generated sticks (onelib/make_pair.py); no device contact.

    python mods/tests/verify_usb_plus.py --out DIR"""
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
make = [sys.executable, str(root / 'onelib' / 'make_pair.py')]
for name, args in (('export', ['--pdb', '1-300', '--plus', 'none']), ('same', ['--pdb', '1-300', '--plus', '1-300']),
                   ('more', ['--pdb', '1-300', '--plus', '1-800']), ('alone', ['--pdb', 'none', '--plus', '1-400']),
                   ('wrongkey', ['--pdb', '1-300', '--plus', '1-300', '--passphrase', 'not the key'])):
    subprocess.run(make + [str(out / 'usb' / name)] + args, check=True, capture_output=True)


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []


def run(label, command):
    result = subprocess.run(prefix + command, capture_output=True, timeout=900)
    if result.returncode:
        print(label, (result.stdout + result.stderr).decode(errors='replace')[-6000:])
        raise SystemExit(result.returncode)
    return result


sys.path.insert(0, str(root / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402
units = ['tests/test_usb_plus.c', 'shell_runtime_core.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c',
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
binary = out / 'test-usb-plus'
run('build', ['gcc', *asan, '-Wl,--gc-sections', *map(linux, objects), '-pthread', '-lm', '-o', linux(binary)])
print(run('run', [linux(binary), linux(out / 'usb')]).stdout.decode(), end='')
tsan = flags + ['-fsanitize=thread']
tbinary = out / 'test-usb-plus-tsan'
run('build-tsan', ['gcc', *tsan, '-Wl,--gc-sections', *map(linux, [root / u for u in units]), '-pthread', '-lm', '-o', linux(tbinary)])
print(run('run-tsan', ['setarch', 'x86_64', '-R', linux(tbinary), linux(out / 'usb')]).stdout.decode(), end='')
print('PASS TSan: no data race between the worker, the openers and the Plus check')
