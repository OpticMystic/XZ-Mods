# SPDX-License-Identifier: MIT
"""A 13,000-track, 400-playlist stick through the real runtime worker, resolver and CLASSIC waveform loader
(tests/test_large_browse.c): analysis files opened per LOAD, previews before the analysis index, BACK and TAG TRACK deep
in a list, every playlist in ADD TO PLAYLIST. ASan/UBSan, then TSan. Synthetic export; no device contact.

    python mods/tests/verify_large_browse.py --out DIR [--section NAME] [--source MODS] [--no-tsan] [--tsan-cc 'zig cc']

--tsan-cc: gcc 12's TSan needs a personality() call that a container's default seccomp profile refuses; zig's does not.
--source runs this test over another mods folder (a before measurement: every section fails on the code before it)."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parent
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--section', default='')
p.add_argument('--source', type=Path, default=here.parent)
p.add_argument('--no-tsan', action='store_true')
p.add_argument('--tsan-cc', default='gcc')
a = p.parse_args()
root = a.source.resolve()
out = a.out.resolve()
if out.exists():
    shutil.rmtree(out)
out.mkdir(parents=True)
sys.path.insert(0, str(here.parent / 'pdb'))
sys.path.insert(0, str(root / 'shell'))
from make_large_export import make_shaped  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402
export = out / 'export.pdb'
export.write_bytes(make_shaped(13000))


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []


def run(label, command, timeout=900):
    result = subprocess.run(prefix + command, capture_output=True, timeout=timeout)
    if result.returncode:
        print(label, (result.stdout + result.stderr).decode(errors='replace')[-12000:])
        raise SystemExit(result.returncode if result.returncode > 0 else 1)
    return result


# The test includes "../shell_runtime.c": it is compiled from a tests folder beside the source under test.
test = here / 'test_large_browse.c'
if root != here.parent:
    test = root / 'tests' / test.name
    if not test.exists() or test.read_bytes() != (here / test.name).read_bytes():
        shutil.copyfile(here / test.name, test)
units = [test] + [root / u for u in (
    'shell_runtime_core.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'shell_mysettings.c',
    'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
    'ui/layered_wave_source.c', 'ui/layered_wave.c', 'plus_rows.c')] + [root / 'shell' / n for n in SHELL_SOURCES]
flags = ['-std=gnu11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections',
         '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation']
link = ['-Wl,--gc-sections', '-pthread', '-lm']
# The files that open analysis files count what they open and take their clock from the test.
for i, unit in enumerate(units):
    if unit.name in ('shell_analysis.c', 'layered_wave_source.c'):
        units[i] = out / ('counted_' + unit.name)
        units[i].write_text('#define fopen large_browse_fopen\n#define time large_browse_time\n'
                            f'#include "{linux(unit)}"\n', encoding='utf-8')
# The stick on Linux's own file system, removed afterwards.
script = ('t=$(mktemp -d "${HOME:-/tmp}/xz-large-browse-XXXXXX") && mkdir -p "$t/stick/PIONEER/rekordbox" && '
          'cp "$1" "$t/stick/PIONEER/rekordbox/export.pdb" && "$2" "$t" $3; rc=$?; rm -rf "$t"; exit $rc')


def build(name, sanitizer, compiler=('gcc',)):
    objects = [out / f'{name}-{i}.o' for i in range(len(units))]
    binary = out / name
    if compiler[0] == 'gcc':
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(lambda i: run(f'compile {units[i].name}', [*compiler, *flags, *sanitizer, '-c', linux(units[i]), '-o', linux(objects[i])]),
                          range(len(units))))
    else:  # zig puts its whole TSan runtime into each object of a separate compile
        objects = units
        sanitizer = [*flags, *sanitizer]
    run('link', [*compiler, *sanitizer, *map(linux, objects), *link, '-o', linux(binary)])
    print(run('run ' + name, ['bash', '-c', script, 'x', linux(export), linux(binary), a.section]).stdout.decode(), end='')


build('large-browse-asan', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie'])
if not a.no_tsan:
    zig = a.tsan_cc.split()[0].endswith('zig')
    build('large-browse-tsan', ['-fsanitize=thread'] + (['-fno-sanitize=undefined', '-Wno-division-by-zero'] if zig else []), a.tsan_cc.split())
    print('PASS TSan: no data race between the worker, the openers and the shell')
