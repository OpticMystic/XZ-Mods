"""Compile and run the shell's host tests with live assertions."""
import argparse
from pathlib import Path
import subprocess
import tempfile
from shell_sources import SHELL_SOURCES

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig', required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parent
common = [str(Path(args.zig).resolve()), 'cc', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror']
with tempfile.TemporaryDirectory(prefix='xz-shell-test-') as folder:
    # Every test_*.c is its own program over the whole shell, so a screen family adds a test without editing this file.
    tests = sorted(root.glob('test_*.c'))
    for name, sources in {test.stem: [*SHELL_SOURCES, test.name] for test in tests}.items():
        output = Path(folder) / (name + '.exe')
        subprocess.run(common + ['-UNDEBUG'] + [str(root / p) for p in sources] + ['-o', str(output)], check=True)
        subprocess.run([str(output)], check=True, cwd=folder)
    negative = subprocess.run(common + ['-DNDEBUG', '-c', str(root / 'test_shell.c'), '-o', str(Path(folder) / 'negative.o')], capture_output=True, text=True)
    if negative.returncode == 0 or 'Shell acceptance requires active assertions' not in negative.stderr:
        raise RuntimeError('Missing assertion rejection')

    # Fail-on-revert check for the un-begun BROWSE sidebar rail scroll vs touch hit-test bug.
    browse_src = (root / 'shell_browse.c').read_text(encoding='utf-8')
    mutants = [
        ('unbegun rail scroll fallback',
         'int first=top_view(u)->focus?rail_first(n):rail_window(st.rail_first,cursor,n);',
         'int first=top_view(u)->focus?rail_first(n):sh_max(0,sh_min(cursor,n-RAIL_SLOTS));'),
        ('begin omits SEARCH rail entry',
         'int entries[RAIL_MAX],n=rail_entries(m,entries);',
         'int entries[RAIL_MAX],n=0;if(b)for(int k=0;k<XZ_SHELL_CAT_COUNT;k++)if((b->category_known>>k)&1)entries[n++]=k;'),
    ]
    base_objs = []
    for src in SHELL_SOURCES:
        if src == 'shell_browse.c':
            continue
        obj = Path(folder) / (Path(src).stem + '_mut.o')
        subprocess.run(common + ['-UNDEBUG', '-c', str(root / src), '-o', str(obj)], check=True)
        base_objs.append(str(obj))
    test_obj = Path(folder) / 'test_rail_first_tap_mut.o'
    subprocess.run(common + ['-UNDEBUG', '-c', str(root / 'test_rail_first_tap.c'), '-o', str(test_obj)], check=True)
    for label, target, replacement in mutants:
        if browse_src.count(target) < 1:
            raise RuntimeError(f'Missing mutant target in shell_browse.c for {label}')
        mutated_c = Path(folder) / 'shell_browse.c'
        mutated_c.write_text(browse_src.replace(target, replacement, 1), encoding='utf-8')
        mutated_exe = Path(folder) / 'mutant_rail.exe'
        subprocess.run(common + ['-UNDEBUG', '-I' + str(root), str(mutated_c), *base_objs, str(test_obj), '-o', str(mutated_exe)], check=True)
        res = subprocess.run([str(mutated_exe)], capture_output=True, text=True, cwd=folder)
        if res.returncode == 0:
            raise RuntimeError(f'Mutant survived ({label}): test_rail_first_tap did not fail on revert')
print('PASS assertion rejection and fail-on-revert mutants')

# The screens describe what a setting does; they never tell the DJ how to get somewhere.
NAVIGATION = ['HOLD MENU', 'STOCK SCREEN', 'TO CHANGE IT', 'PUSH, THEN', 'TURN TO MOVE', 'SHORTCUT TO CLOSE',
              'THIS BUILD CANNOT', 'TOUCH AGAIN OR PUSH', 'GO TO ']
for path in sorted([*root.glob('shell*.c'), *root.glob('shell*.h'), *root.glob('*fixtures.h'), *root.glob('preview*.c')]):
    text = path.read_text(encoding='utf-8').upper()
    found = [phrase for phrase in NAVIGATION if '"' in text and any(phrase in line and '"' in line for line in text.splitlines())]
    if found:
        raise RuntimeError(f'{path.name}: navigation wording on screen: {found}')
print('PASS no navigation instructions in screen text')
