"""Stem memory stays where it is while the audio threads read it (stem_pool.c): the ARM branch, under qemu. Copies that do not
lock it, or lock only a part, must fail.

  python audio/tests/verify_stem_pool_locked.py"""
import shutil, subprocess, sys, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[2]
if not shutil.which('arm-linux-gnueabi-gcc') or not shutil.which('qemu-arm'):
    print('SKIPPED: needs arm-linux-gnueabi-gcc and qemu-arm')
    sys.exit(77)
LOCK = 'else (void)xz_lowzone_mlock(map, XZ_STEM_EXTENT_BYTES);'
text = (root / 'audio/stem_pool.c').read_text(encoding='utf-8')
BROKEN = {'leaves it to the kernel': '', 'locks one piece of it': 'else (void)xz_lowzone_mlock(map, XZ_LOWZONE_PIECE);',
          'locks all at once': 'else (void)mlock(map, XZ_STEM_EXTENT_BYTES);'}
with tempfile.TemporaryDirectory(prefix='xz-stem-locked-') as folder:
    def run(name, source):
        tree = Path(folder) / name
        (tree / 'audio/tests').mkdir(parents=True)
        (tree / 'ram').mkdir()
        (tree / 'audio/stem_pool.c').write_text(source, encoding='utf-8')
        for file in ('audio/stem_pool.h', 'audio/stem_arbiter.h', 'ram/lowzone.h', 'xz_mutex.h', 'clock_compat.h', 'xz_wake.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'audio/tests/test_stem_pool_locked.c', tree / 'audio/tests')
        subprocess.run(['arm-linux-gnueabi-gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-static', '-pthread',
                        str(tree / 'audio/tests/test_stem_pool_locked.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run(['qemu-arm', str(tree / 'test')], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:] or 'failed')
    assert text.count(LOCK) == 1
    for index, (name, new) in enumerate(BROKEN.items()):
        if run(f'broken-{index}', text.replace(LOCK, new)).returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
