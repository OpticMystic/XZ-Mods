"""The kernel hands free pages to a core one at a time (page_batches.c). Host test with ASan/UBSan and TSan on ordinary
files; broken copies must fail.

  python tests/verify_page_batches.py"""
import os, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'page_batches.c').read_text(encoding='utf-8')
BROKEN = {
    'in one step': ('for (int step = 0; step < STEPS; step++)', 'for (int step = STEPS - 1; step < STEPS; step++)'),
    'leaves an earlier build\'s value': ('known |= !strcmp(text, steps[step]);', ';'),
    'does not wait for the cores': ('if (held == CORES - 1 && !__atomic', 'if (!__atomic'),
    'takes any core for held': ('a.placed, __ATOMIC_ACQUIRE) == CORES;', 'a.placed, __ATOMIC_ACQUIRE) > 0;'),
    'tries once': ('!done && tries < TRIES', '!done && tries < 1'),
    'changes it again': ('if (!known || lseek', 'if (lseek'),
    'no switch': ('if (!access(XZ_PAGE_BATCHES_OFF, F_OK)) return 0;', ''),
    'lets go early': ('turn < LONGEST_HOLD', 'turn < 1u'),
}
with tempfile.TemporaryDirectory(prefix='xz-page-batches-') as folder:
    os.chmod(folder, 0o755)
    def run(name, source, *extra, sanitizer='address,undefined'):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'page_batches.c').write_text(source, encoding='utf-8')
        for file in ('page_batches.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_page_batches.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=' + sanitizer,
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_page_batches.c'), '-o', str(tree / 'test'), '-lpthread'], check=True)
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
    thread = run('threads', text, sanitizer='thread')
    if thread.returncode:
        raise SystemExit(thread.stderr[-3000:])
    print('PASS under the thread sanitizer')
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"page_batches.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_page_batches_set()' in (root / 'slab_orders.c').read_text(encoding='utf-8')
print('PASS linked and started')
