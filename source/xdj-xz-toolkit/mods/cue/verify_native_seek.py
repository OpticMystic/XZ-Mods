"""The seek of decks 1/2 is refused while a track loads (it could hang the load for ever). Needs arm-linux-gnueabi-gcc and qemu-arm."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent


def run(folder, native):
    source, binary = folder / 'native.c', folder / 'test'
    source.write_text(native, newline='')
    subprocess.run(['arm-linux-gnueabi-gcc', '-marm', '-march=armv7-a', '-O2', '-UNDEBUG', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-static',
                    '-Wl,-Ttext-segment=0x20000000', '-I', str(ROOT), '-I', str(ROOT.parent), str(source), str(ROOT / 'test_native_seek.c'), '-o', str(binary)], check=True)
    return subprocess.run(['qemu-arm', str(binary)], capture_output=True, text=True)


with tempfile.TemporaryDirectory(prefix='xz-native-seek-') as folder:
    folder = Path(folder)
    native = (ROOT / 'native.c').read_text().replace('#include "../runtime.h"', '#include "runtime.h"')
    good = run(folder, native)
    assert good.returncode == 0, good.stdout + good.stderr
    print(good.stdout.strip())
    guard = '||!xz_cue_native_loaded(deck)) return 0;'
    assert native.count(guard) == 1
    broken = run(folder, native.replace(guard, ') return 0;'))
    assert broken.returncode and 'Assertion' in broken.stderr, 'a copy without the guard passed'
    print('PASS the copy without the guard fails')
runtime = (ROOT.parent / 'runtime.c').read_text()
at = runtime.index('int xz_runtime_bench_transport(')
body = runtime[at:runtime.index('\n}', at)]
assert body.index('if(operation==3&&!xz_cue_native_loaded(deck))return -9;') < body.index('int accepted=')
print('PASS the bench seek looks first too')
