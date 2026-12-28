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
assert len(words) == 15, len(words)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def word_at(address):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from('<I', data, offset + address - start)[0]
    for address, word in words:
        assert word_at(address) == word, hex(address)
        if word >> 24 == 0xeb:                      # the calls: of the imports that are changed, and of startThread(int)?
            target = address + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4
            assert target == {0x35a904: 0xfb90, 0x35aab4: 0xed5c, 0x33160: 0x34dbbc}[address], hex(target)
    # The import's slot, from its three instructions (add ip, pc; add ip, ip; ldr pc, [ip, #n]!).
    rotate = lambda w: ((w & 0xff) >> 2 * (w >> 8 & 15) | (w & 0xff) << 32 - 2 * (w >> 8 & 15)) & 0xffffffff
    for stub, name in ((0xfb90, 'IMPORT_CREATE'), (0xed5c, 'IMPORT_PRIORITY')):
        slot = stub + 8 + rotate(word_at(stub)) + rotate(word_at(stub + 4)) + (word_at(stub + 8) & 0xfff)
        assert slot == int(re.search(r'#define ' + name + r' (0x[0-9a-f]+)u', text).group(1), 16), hex(slot)
    # juce's scale: priority 7 becomes 81, and no other of 0 to 10 does.
    assert [p for p in range(11) if 126 * p // 11 + 1 == 81] == [7]
    # The reader is the only start with a constant 7 (startThread(int) and setPriority(int); two starts take a variable).
    calls = []
    for kind, offset, start, _, size in loads:
        if kind != 1 or start != min(l[2] for l in loads if l[0] == 1): continue
        code = struct.unpack_from('<%dI' % (min(size, 0x3a0000) // 4), data, offset)
        for i, word in enumerate(code):
            if word >> 24 == 0xeb and start + i * 4 + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4 in (0x34dbbc, 0x34db74):
                if 0xe3a01007 in code[max(0, i - 3):i]: calls.append(start + i * 4)
    assert calls == [0x33160], [hex(c) for c in calls]
    print("PASS the listed instructions are the player's, the calls are of the changed imports, and the slots are theirs")
BROKEN = {
    'no second attempt': ('if (result->first_error != EAGAIN && result->first_error != ENOMEM) return result->first_error;', 'return result->first_error;'),
    'a larger stack is tried': ('smaller[i] >= had || ', ''),
    'the attributes are lost': ('attributes = *asked; ', 'pthread_attr_init(&attributes); '),
    'a failure is reported as a thread': ('return result->stack ? 0 : result->first_error;', 'return 0;'),
    'a stack below the least': ('smaller[i] < least || ', ''),
    'any thread may get the smallest': ('entry == JUCE_ENTRY ? MIB / 4 : MIB', 'MIB / 4'),
    'the reader keeps its priority': ('asked == READER_ASKED ? READER_GIVEN : asked', 'asked'),
    'every thread gets the reader\'s': ('asked == READER_ASKED ? READER_GIVEN : asked', 'READER_GIVEN'),
    'level with the decks': ('READER_GIVEN = 58', 'READER_GIVEN = 59'),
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
assert 'xz_stock_reader_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
print('PASS linked and started')
