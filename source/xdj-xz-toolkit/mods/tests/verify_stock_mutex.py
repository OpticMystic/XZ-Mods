"""The mutexes stock's audio thread shares with others lend priority (stock_mutex.c). Host test with ASan/UBSan, broken copies
that must fail, and, with --firmware RBP, the listed instructions compared with the player of firmware 1.26.

  python tests/verify_stock_mutex.py [--firmware RBP]"""
import argparse, re, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'stock_mutex.c').read_text(encoding='utf-8')
words = [(int(a, 16), int(w, 16)) for a, w in re.findall(r'\{(0x[0-9a-f]{6})u, (0x(?:e[0-9a-f]{7}|004c4170))u\}', text)]
assert len(words) == 29, len(words)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]
    for address, word in words:
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        assert struct.unpack_from('<I', data, offset + address - start)[0] == word, hex(address)
        if word >> 24 == 0xeb:                      # a call: of the import that is changed?
            target = address + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4
            assert target == {0x357cd4: 0xf0c8, 0x357c80: 0xf77c, 0x35b17c: 0xf77c, 0x357c40: 0xeda4, 0x13fcbc: 0xe954, 0x13fda4: 0xfe90}.get(address, 0xe984), hex(target)
    offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= 0x4c4170 < v + size)
    assert struct.unpack_from('<6I', data, offset + 0x4c4170 - start) == (0, 0, 0, 2, 0, 0), 'dsp_mtx_errorcheck_pre'
    seen = sum(data[o:o + size].count(struct.pack('<I', 0x4c4170)) for kind, o, _, _, size in loads if kind == 1)
    assert seen == 2, 'only dis_dsp_pre and ena_dsp_pre use dsp_mtx_errorcheck_pre'
    print("PASS the listed instructions are the player's, and each calls the import that is changed")
BROKEN = {
    'nothing lends': ('!pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_INHERIT)', '!pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_NONE)'),
    'every mutex lends': ('from != makers[i].call + 4u', '0'),
    'the event does not lend': ('    {0x357b44u, 0xebf2db8eu},', '    {0x357b48u, 0xebf2db8eu},'),
    'a signal wakes nobody': ('FUTEX_WAKE | FUTEX_PRIVATE_FLAG, INT_MAX', 'FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 0'),
    'a signal wakes one': ('FUTEX_WAKE | FUTEX_PRIVATE_FLAG, INT_MAX', 'FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1'),
    'the time is never up': ('until ? &end : NULL, NULL,', 'NULL, NULL,'),
    'a signal takes the lock of glibc': ('    __atomic_add_fetch(signals_of(event), 1u, __ATOMIC_SEQ_CST);', '    pthread_cond_broadcast(event); __atomic_add_fetch(signals_of(event), 1u, __ATOMIC_SEQ_CST);'),
    'the one that is always there does not lend': ('pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_INHERIT)) return -1;', 'pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_NONE)) return -1;'),
    'the one that is always there loses its type': ('PTHREAD_MUTEX_ERRORCHECK_NP) || pthread', 'PTHREAD_MUTEX_NORMAL) || pthread'),
    'one in use is made anew': ('memcmp(mutex, &untouched, sizeof untouched)', '!sizeof untouched'),
    'the type is lost': ('(lending = *asked, 0)', 'pthread_mutexattr_init(&lending)'),
}
with tempfile.TemporaryDirectory(prefix='xz-stock-mutex-') as folder:
    folder = Path(folder)
    (folder / 'words').write_text(''.join(f'{a:x} {w:x}\n' for a, w in words))

    def run(name, source, *extra):
        tree = folder / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stock_mutex.c').write_text(source, encoding='utf-8')
        for file in ('stock_mutex.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_stock_mutex.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-DXZ_STOCK_MUTEX_NO_RUNTIME', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_stock_mutex.c'), '-pthread', '-o', str(tree / 'test')], check=True)
        try:
            return subprocess.run([str(tree / 'test'), str(folder / 'words')], capture_output=True, text=True, timeout=60 if name == 'good' else 10)
        except subprocess.TimeoutExpired:  # asleep for good
            return subprocess.CompletedProcess([], 1, '', 'timeout')

    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"stock_mutex.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_stock_mutex_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
print('PASS linked and started')
