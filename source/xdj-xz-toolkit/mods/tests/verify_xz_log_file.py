"""The mods' log in RAM has a limit (xz_log_file.h, xz_log in runtime.c). Host test with ASan/UBSan and TSan, and broken copies
that must fail.

  python tests/verify_xz_log_file.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'xz_log_file.h').read_text(encoding='utf-8')
BROKEN = {
    'never moved': ('&& !rename(path, older)) {', '&& 0) {'),
    'the new file is left to the next caller': ('O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);\n                    if (begun', 'O_WRONLY | O_APPEND | O_CLOEXEC, 0666);\n                    if (begun'),
    'never looks at the size': ('>= look_every) {', '== 0xfffffffeu) {'),
    'a real-time caller moves it': ('else if (!may_move || may_move()) {', 'else {'),
}
with tempfile.TemporaryDirectory(prefix='xz-log-') as folder:
    def run(name, source, sanitize, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'out').mkdir()
        (tree / 'xz_log_file.h').write_text(source, encoding='utf-8')
        shutil.copy(root / 'tests/test_xz_log_file.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=' + sanitize, '-fno-sanitize-recover=all',
                        str(tree / 'tests/test_xz_log_file.c'), '-pthread', '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(tree / 'out')], capture_output=True, text=True, timeout=300)
    for sanitize in ('address,undefined', 'thread'):
        good = run('good-' + sanitize[:3], text, sanitize)
        print(good.stdout.strip(), '(' + sanitize + ')')
        if good.returncode:
            raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), 'address,undefined', '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
runtime = (root / 'runtime.c').read_text(encoding='utf-8')
assert 'xz_log_append("/dev/shm/xz-mods.log", "/dev/shm/xz-mods.log.1", XZ_LOG_LIMIT' in runtime and 'O_APPEND' not in runtime.split('void xz_log(')[1].split('}')[0]
print('PASS xz_log uses it')
