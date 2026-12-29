"""DECK 1/2 are opened with a ring of eight periods, which a late interrupt does not stop, and are heard when stock's are (the long
ring of block_order.c). Host test with ASan/UBSan on a model of the DMA engine, its interrupt, ALSA of Linux 3.0.101 and stock's audio
thread, with 2 and with 8 periods; broken copies must fail. With --firmware RBP the call's words are looked up in the unit's player.

  python tests/verify_long_ring.py [--firmware RBP]"""
import argparse, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
texts = {name: (root / name).read_text(encoding='utf-8') for name in ('block_order.c', 'block_order.h')}
BROKEN = {
    'forgets the 128 frames at a start': ('block_order.c', '        r->led = 1;\n        return XZ_BLOCK_AHEAD;', '        return XZ_BLOCK_WRITE;'),
    'one block too many': ('block_order.h', '#define XZ_BLOCK_LEAD 2u', '#define XZ_BLOCK_LEAD 3u'),
    'one block too few': ('block_order.h', '#define XZ_BLOCK_LEAD 2u', '#define XZ_BLOCK_LEAD 1u'),
    'takes the wrap of the counters for a start': ('block_order.c', 'if (!written && played < boundary / 2u) {', 'if (!written) {'),
    'writes a block whose place is over': ('block_order.c', '{ r->silent++; return XZ_BLOCK_PAST; }', '{ r->silent++; }'),
    'leaves out the block that is being played': ('block_order.c', 'r->led && behind >= block &&', 'r->led &&'),
    'leaves blocks out of a ring it did not start': ('block_order.c', 'r->led && behind >= block &&', 'behind >= block &&'),
    'keeps two periods': ('block_order.c', '? XZ_BLOCK_LONG_PERIODS : asked', '? asked : asked'),
    'changes any number of periods': ('block_order.c', 'asked == XZ_BLOCK_STOCK_PERIODS && !off', '!off'),
    'does not look at the switch': ('block_order.c', 'asked == XZ_BLOCK_STOCK_PERIODS && !off', 'asked == XZ_BLOCK_STOCK_PERIODS'),
    'has the counters start again elsewhere': ('block_order.c', 'boundary * 2u <= 0x7fffffffu - frames', 'boundary * 2u <= 0x3fffffffu - frames'),
    'does not count a late interrupt': ('block_order.c', 'if (counted >= 2u && counted', 'if (counted >= 9u && counted'),
    'counts a start as a late interrupt': ('block_order.c', 'counted <= 4u * r->periods', 'counted'),
    'takes any player': ('block_order.c', 'word != guards[i].word) return -1;\n    return 0;', 'word == 1u) return -1;\n    return 0;'),
    'forgets a ring that is told again': ('block_order.c', 'if (there == file + 1) { __atomic_store_n(&known[i].periods, periods, __ATOMIC_RELEASE); return 0; }', 'if (there == file + 1) return 0;'),
}
with tempfile.TemporaryDirectory(prefix='xz-long-ring-') as folder:
    def run(name, changed, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        for file, text in changed.items():
            (tree / file).write_text(text, encoding='utf-8')
        shutil.copy(root / 'tests/test_long_ring.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', str(tree / 'tests/test_long_ring.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), *([str(args.firmware)] if args.firmware else [])], capture_output=True, text=True, timeout=300)
    good = run('good', texts)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (file, old, new)) in enumerate(BROKEN.items()):
        assert texts[file].count(old) == 1, name
        if run(f'broken-{index}', {**texts, file: texts[file].replace(old, new)}, '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
# The unit's half, which no host runs: both imports are changed before the player opens its streams, and the pointer is moved by the library.
runtime = (root / 'runtime.c').read_text(encoding='utf-8')
assert runtime.index('xz_block_ring_start()') < runtime.index('xz_kernel_guard_start()'), 'the constructor starts it'
for part in ('if (!access(XZ_BLOCK_LONG_OFF, F_OK)) return 1;', 'snd_pcm_forward(pcm, XZ_BLOCK_LEAD * frames)', 'if (snd_pcm_forward(pcm, frames) == (long)frames) return (long)frames;',
             '(periods || !long_ring)', '*periods = xz_block_ring_periods(*periods, 0);'):
    assert texts['block_order.c'].count(part) == 1, part
print('PASS started before the streams are opened')
