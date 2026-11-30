"""MODERN's stick discovery (shell_media.h) on disposable fake /media, /sys/block and mount tables:
test_shell_media.c (identity, stale mounts, reinsertion) and test_shell_media_stock.c (every layout the stock
player mounts and browses). Host gcc (WSL on Windows); never reads this machine's own mount table.

Usage: python mods/tests/verify_shell_media.py [--header DIR] [--before-mounted]
--header compiles the tests against another shell_media.h (a before measurement); --before-mounted for a
header without xz_shmedia_mounted (release 0.6.0)."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--header', type=Path)
p.add_argument('--before-mounted', action='store_true')
a = p.parse_args()

def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s

prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
failed = 0
for test in (['test_shell_media_stock.c'] if a.header else ['test_shell_media.c', 'test_shell_media_stock.c']):
    with tempfile.TemporaryDirectory(prefix='xz-shell-media-') as folder:
        source = Path(folder) / test
        source.write_bytes((root / test).read_bytes())
        header = (a.header or root) / 'shell_media.h'
        (Path(folder) / 'shell_media.h').write_bytes(header.read_bytes())
        flags = ['-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O1', '-g', '-UNDEBUG']
        if a.before_mounted:
            flags.append('-DXZ_SHMEDIA_BEFORE_MOUNTED')
        binary = Path(folder) / 'test'
        run = subprocess.run(prefix + ['bash', '-c', 'gcc "${@:1:$#-1}" -o "${@: -1}" && "${@: -1}"', 'run', *flags,
                                       linux(source), linux(binary)], capture_output=True, text=True)
        print(run.stdout + run.stderr, end='')
        print(f'{test}: exit {run.returncode}')
        failed += run.returncode != 0
raise SystemExit(1 if failed else 0)
