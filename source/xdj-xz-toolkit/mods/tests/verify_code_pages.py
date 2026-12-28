"""The audio thread takes no page fault on code it runs for the first time (code_pages.c). Host test on real page faults;
a copy that skips most pages must fail.

  python tests/verify_code_pages.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'code_pages.c').read_text(encoding='utf-8')
step = 'i += PAGE - ('
assert text.count(step) == 1
with tempfile.TemporaryDirectory(prefix='xz-code-pages-') as folder:
    for name, source, passes in (('good', text, True), ('skips', text.replace(step, 'i += 64u * PAGE - ('), False)):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'code_pages.c').write_text(source, encoding='utf-8')
        for file in ('code_pages.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_code_pages.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-I' + str(root), str(tree / 'tests/test_code_pages.c'),
                        '-pthread', '-o', str(tree / 'test')], check=True)
        done = subprocess.run([str(tree / 'test')], capture_output=True, text=True)
        if (done.returncode == 0) != passes:
            raise SystemExit(f'{name}: {done.stdout}{done.stderr}')
        print(done.stdout.strip() or f'PASS the broken copy "{name}" fails')
assert '"code_pages.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_code_pages_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked and served')
