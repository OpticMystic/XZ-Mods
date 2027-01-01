# SPDX-License-Identifier: MIT
"""The database seam that lets decks 1/2 load tracks only in Device Library Plus (plus_rows_hook.c, plus_rows.c), on
the host with stand-ins for stock's select and row accessors (tests/test_plus_seam.c). ASan/UBSan, then TSan.

    python mods/tests/verify_plus_seam.py --out DIR"""
import argparse
import os
import platform
from pathlib import Path
import shutil
import subprocess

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
units = [root / 'tests' / 'test_plus_seam.c', root / 'plus_rows.c']
flags = ['-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-pthread']
for label, extra, env in (('asan', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], []),
                          ('tsan', ['-fsanitize=thread'], ['setarch', platform.machine().lower().replace('amd64','x86_64').replace('arm64','aarch64'), '-R'])):
    binary = out / ('test-plus-seam-' + label)
    r = subprocess.run(prefix + ['gcc', *flags, *extra, *[linux(u) for u in units], '-o', linux(binary)], capture_output=True, timeout=600)
    if r.returncode:
        print((r.stdout + r.stderr).decode(errors='replace')[-6000:])
        raise SystemExit(r.returncode)
    r = subprocess.run(prefix + env + [linux(binary)], capture_output=True, timeout=600)
    text = (r.stdout + r.stderr).decode(errors='replace')
    print(f'--- {label}\n{text.strip()}')
    if r.returncode:
        raise SystemExit(r.returncode)
print('PASS verify_plus_seam (ASan/UBSan and TSan)')
