"""A MODS worker takes 2 MiB of address space for its stack, not 8 MiB, and runs on cores 0 and 2 (xz_thread.c). Host test with
ASan/UBSan and TSan, and broken copies that must fail.

  python tests/verify_xz_thread.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'xz_thread.c').read_text(encoding='utf-8')
BROKEN = {
    'the default stack': ('if (!error) error = pthread_attr_setstacksize(&attributes, XZ_WORKER_STACK);', ''),
    'a larger stack': ('((size_t)2u << 20)', '((size_t)4u << 20)'),
    'a plain thread with the default stack': ('int error = pthread_attr_setstacksize(&attributes, XZ_WORKER_STACK);', 'int error = 0;'),
    'any core': ('CPU_SET(0, &cores); CPU_SET(2, &cores);', 'CPU_SET(0, &cores); CPU_SET(1, &cores); CPU_SET(2, &cores);'),
}
with tempfile.TemporaryDirectory(prefix='xz-thread-') as folder:
    def run(name, source, sanitize, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'xz_thread.c').write_text(source, encoding='utf-8')
        shutil.copy(root / 'xz_thread.h', tree / 'xz_thread.h')
        shutil.copy(root / 'tests/test_xz_thread.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=' + sanitize, '-fno-sanitize-recover=all',
                        str(tree / 'tests/test_xz_thread.c'), '-pthread', '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test')], capture_output=True, text=True, timeout=60)
    for sanitize in ('address,undefined', 'thread'):
        good = run('good-' + sanitize[:3], text, sanitize)
        print(good.stdout.strip(), '(' + sanitize + ')')
        if good.returncode:
            raise SystemExit(good.stderr[-3000:])
        if good.stdout.startswith('SKIP'):
            raise SystemExit(0)
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), 'address,undefined', '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
callers = ('extra_decks.c', 'extra_player.c', 'usb_release.c', 'live_stems.c', 'audio/usb_transport/usb_transport.c', 'ota/native_update.c')
import re
for name in callers:
    source = (root / name).read_text(encoding='utf-8')
    assert 'XZ_THREAD_CREATE(' in source and 'xz_thread.h"' in source and not re.search(r'pthread_create\([^;]*,\s*NULL\s*,[^;]*,[^;]*\)', source), name
print(f'PASS {len(callers)} MODS files start their threads with the 2 MiB stack')
