"""DECK 1/2 write a block only when the kernel has counted the one before it there (block_order.c). Host test with ASan/UBSan on a
model of the card's ring; broken copies must fail. With --firmware RBP the import's words are looked up in the unit's player.

  python tests/verify_block_order.py [--firmware RBP]"""
import argparse, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'block_order.c').read_text(encoding='utf-8')
BROKEN = {
    'never waits': ('naps < XZ_BLOCK_NAPS)', 'naps < 0u)'),
    'waits for ever': (' && naps < XZ_BLOCK_NAPS)', ' && naps < 4000000u)'),
    'waits for nothing written ahead': ('written - played <= XZ_BLOCK_RING', 'written - played - 1u < XZ_BLOCK_RING'),
    'waits when late too': ('written - played <= XZ_BLOCK_RING', 'played - written <= XZ_BLOCK_RING'),
    'takes any player': ('word != guards[i].word) return -1;\n    if (read(context, IMPORT,', 'word == 1u) return -1;\n    if (read(context, IMPORT,'),
    'takes an unbound import': ('*original >= PLAYER_END', '1'),
}
with tempfile.TemporaryDirectory(prefix='xz-block-order-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'block_order.c').write_text(source, encoding='utf-8')
        shutil.copy(root / 'block_order.h', tree)
        shutil.copy(root / 'tests/test_block_order.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', str(tree / 'tests/test_block_order.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), *([str(args.firmware)] if args.firmware else [])], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"block_order.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_block_order_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked and started')
