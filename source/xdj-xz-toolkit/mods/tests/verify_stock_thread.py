"""A thread the player is refused for lack of address space is created with a smaller stack (stock_thread.c). Host test with
ASan/UBSan and with TSan, broken copies that must fail, and, with --firmware RBP, the listed instructions compared with the
player of firmware 1.26.

  python tests/verify_stock_thread.py [--firmware RBP]"""
import argparse, re, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'stock_thread.c').read_text(encoding='utf-8')
words = [(int(a, 16), int(w, 16)) for a, w in re.findall(r'\{(0x[0-9a-f]{6})u, (0x[0-9a-f]{8})u\}', text)]
assert len(words) == 8, len(words)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def word_at(address):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from('<I', data, offset + address - start)[0]
    for address, word in words:
        assert word_at(address) == word, hex(address)
        if word >> 24 == 0xeb:                      # the call: of the import that is changed?
            target = address + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4
            assert target == 0xfb90, hex(target)
    # The import's slot, from its three instructions (add ip, pc; add ip, ip; ldr pc, [ip, #n]!).
    rotate = lambda w: ((w & 0xff) >> 2 * (w >> 8 & 15) | (w & 0xff) << 32 - 2 * (w >> 8 & 15)) & 0xffffffff
    slot = 0xfb90 + 8 + rotate(word_at(0xfb90)) + rotate(word_at(0xfb94)) + (word_at(0xfb98) & 0xfff)
    assert slot == int(re.search(r'#define IMPORT_CREATE (0x[0-9a-f]+)u', text).group(1), 16), hex(slot)
    print("PASS the listed instructions are the player's, the call is of pthread_create, and the slot is its import's")
BROKEN = {
    'no second attempt': ('if (result->first_error != EAGAIN && result->first_error != ENOMEM) return result->first_error;', 'return result->first_error;'),
    'a larger stack is tried': ('smaller[i] >= had || ', ''),
    'the attributes are lost': ('attributes = *asked; ', 'pthread_attr_init(&attributes); '),
    'a failure is reported as a thread': ('return result->stack ? 0 : result->first_error;', 'return 0;'),
    'a stack below the least': ('smaller[i] < least || ', ''),
    'any thread may get the smallest': ('entry == JUCE_ENTRY ? MIB / 4 : MIB', 'MIB / 4'),
    'goes on after another refusal': ('if (result->last_error != EAGAIN && result->last_error != ENOMEM) break;', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-stock-thread-') as folder:
    folder = Path(folder)
    (folder / 'words').write_text(''.join(f'{a:x} {w:x}\n' for a, w in words))

    def run(name, source, sanitize, *extra):
        tree = folder / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stock_thread.c').write_text(source, encoding='utf-8')
        for file in ('stock_thread.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_stock_thread.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-DXZ_STOCK_THREAD_NO_RUNTIME', '-fsanitize=' + sanitize,
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_stock_thread.c'), '-pthread', '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(folder / 'words')], capture_output=True, text=True, timeout=120)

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
assert '"stock_thread.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_stock_thread_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
print('PASS linked and started')
