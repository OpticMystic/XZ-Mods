"""Sticks are read in 64 KiB pieces, the most urgent reader first (stick_queue.c). Host test with ASan/UBSan on a copy of
/sys/block; broken copies must fail.

  python tests/verify_stick_queue.py"""
import os, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'stick_queue.c').read_text(encoding='utf-8')
BROKEN = {
    'does nothing': ('if (!strstr(scheduler, "[noop]") || strcmp(size, "8\\n")) continue;', 'continue;'),
    'keeps the scheduler': ('put(stick, "scheduler", "cfq")', '0'),
    'keeps the small pieces': ('put(stick, "max_sectors_kb", "64")', '0'),
    'takes any scheduler for stock\'s': ('!strstr(scheduler, "[noop]") || ', ''),
    'takes any size for stock\'s': (' || strcmp(size, "8\\n")', ''),
    'stops at the first gap': ('            refused &= ~(1u << i);\n            continue;', '            return changed;'),
    'no switch': ('if (!access(XZ_STICK_QUEUE_OFF, F_OK)) return 0;', ''),
    'says it each second': ('if (bad && refused & 1u << i) continue;', ''),
    'never says it again': ('            refused &= ~(1u << i);\n', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-stick-queue-') as folder:
    os.chmod(folder, 0o755)
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stick_queue.c').write_text(source, encoding='utf-8')
        for file in ('stick_queue.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_stick_queue.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_stick_queue.c'), '-o', str(tree / 'test')], check=True)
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
assert '"stick_queue.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_stick_queue_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked and started')
