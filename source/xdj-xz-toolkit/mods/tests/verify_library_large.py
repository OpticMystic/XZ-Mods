"""Large-library acceptance for MODERN's reader: every BROWSE list of a 60,000-track export builds from the
runtime's 3 MiB starting arena. Host gcc (WSL on Windows); no device, firmware or app execution.

Usage: python mods/tests/verify_library_large.py --out DIR [--tracks N] [--library FILE]
--library builds the test against another shell_library.c (a before measurement)."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
root = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--tracks', type=int, default=60000)
p.add_argument('--library', type=Path, default=root / 'shell_library.c')
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(root / 'pdb'))
sys.path.insert(0, str(root / 'shell'))
from make_fixture import make_many
from shell_sources import SHELL_SOURCES
fixture = out / 'large.pdb'
fixture.write_bytes(make_many(a.tracks))

def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s

prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
units = [root / 'shell' / n for n in SHELL_SOURCES] + [a.library, root / 'usb_folders.c', root / 'usb_file_info.c', root / 'shell_playlists.c', root / 'pdb' / 'pdb.c', root / 'onelib' / 'onelib.c', root / 'onelib' / 'onelib_crypto.c',
                                                      root / 'tests' / 'test_library_large.c']
binary = out / 'test-library-large'
build = subprocess.run(prefix + ['gcc', '-std=gnu11', '-O2', '-UNDEBUG', '-I' + linux(root), *map(linux, units), '-lm',
                                 '-o', linux(binary)], capture_output=True, text=True)
if build.returncode:
    print(build.stdout + build.stderr)
    raise SystemExit(build.returncode)
# Read the export from a Linux folder: through /mnt/c every page read crosses to Windows and takes minutes.
script = ('t=$(mktemp -d "${HOME:-/tmp}/xz-library-large-XXXXXX") && cp "$1" "$t/export.pdb" && "$2" "$t/export.pdb" "$3"; '
          'rc=$?; rm -rf "$t"; exit $rc')
run = subprocess.run(prefix + ['bash', '-c', script, 'run', linux(fixture), linux(binary), str(a.tracks)],
                     capture_output=True, text=True)
print(run.stdout + run.stderr, end='')
if run.returncode:
    raise SystemExit(run.returncode)
# GitHub #8: lists built from the track table equal the reader's own index and search, on this export and on
# a 19,500-track export of a real large library's shape (make_large_export.py).
from make_large_export import make_shaped
shaped = out / 'shaped-19500.pdb'
shaped.write_bytes(make_shaped(19500))
parity = out / 'test-library-parity'
build = subprocess.run(prefix + ['gcc', '-std=gnu11', '-O2', '-UNDEBUG', '-I' + linux(root),
                                 *map(linux, [root / 'shell' / n for n in SHELL_SOURCES] + [a.library, root / 'usb_folders.c', root / 'usb_file_info.c',
                                 root / 'shell_playlists.c', root / 'pdb' / 'pdb.c', root / 'onelib' / 'onelib.c', root / 'onelib' / 'onelib_crypto.c', root / 'tests' / 'test_library_parity.c']), '-lm', '-o', linux(parity)],
                       capture_output=True, text=True, encoding='utf-8', errors='replace')
if build.returncode:
    print(build.stdout + build.stderr)
    raise SystemExit(build.returncode)
script = ('t=$(mktemp -d "${HOME:-/tmp}/xz-library-parity-XXXXXX") && cp "$1" "$t/export.pdb" && "$2" "$t/export.pdb"; '
          'rc=$?; rm -rf "$t"; exit $rc')
for export in (fixture, shaped):
    run = subprocess.run(prefix + ['bash', '-c', script, 'run', linux(export), linux(parity)], capture_output=True,
                         text=True, encoding='utf-8', errors='replace')
    print(run.stdout + run.stderr, end='')
    if run.returncode:
        raise SystemExit(run.returncode)
