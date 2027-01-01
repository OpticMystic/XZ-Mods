"""The kernel's caches of small objects take single pages where one fits (slab_orders.c). Host test with ASan/UBSan on a
copy of /sys/kernel/slab; broken copies must fail.

  python tests/verify_slab_orders.py"""
import os, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'slab_orders.c').read_text(encoding='utf-8')
BROKEN = {
    'does nothing': ('if (fits == order) continue;', 'continue;'),
    'always one page': ('while (fits < order && (reserved >= PAGE << fits || (PAGE << fits) - reserved < size)) fits++;', ''),
    'forgets what the kernel keeps': ('(PAGE << fits) - reserved < size', '(PAGE << fits) < size'),
    'one page too little': ('- reserved < size', '- reserved <= size'),
    'takes a link for a cache': ('lstat(path', 'stat(path'),
    'takes any order': (' || order >= ORDERS', ''),
    'takes size 0': (' || !size', ''),
    'no switch': ('if (!access(XZ_SLAB_ORDERS_OFF, F_OK)) return 0;', ''),
    'says a refusal each time': ('(kept && !refused)', 'kept'),
}
with tempfile.TemporaryDirectory(prefix='xz-slab-orders-') as folder:
    os.chmod(folder, 0o755)
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'slab_orders.c').write_text(source, encoding='utf-8')
        for file in ('slab_orders.h', 'page_batches.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_slab_orders.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_slab_orders.c'), '-o', str(tree / 'test')], check=True)
        work = tree / 'work'
        work.mkdir()
        kwargs = {}
        if os.geteuid() == 0:  # root may write a file that refuses writes: run as nobody
            os.chown(work, 65534, 65534)
            kwargs = {'user': 65534, 'group': 65534, 'extra_groups': []}
        return subprocess.run([str(tree / 'test')], cwd=work, capture_output=True, text=True, timeout=60, **kwargs)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"slab_orders.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_slab_orders_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked and started')
