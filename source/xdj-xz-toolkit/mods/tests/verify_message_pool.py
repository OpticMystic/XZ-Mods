"""Stock's audio thread makes and deletes its messages without the heap's lock (message_pool.c).

Host test with ASan/UBSan and with TSan, broken copies that must fail, and, with --firmware RBP, the listed instructions
compared with the player of firmware 1.26.

  python tests/verify_message_pool.py [--firmware RBP]"""
import argparse, os, re, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'message_pool.c').read_text(encoding='utf-8')
guards = [(int(a, 16), int(w, 16)) for a, w in re.findall(r'\{(0x[0-9a-f]{6})u, (0xe[0-9a-f]{7})u\}', text)]
assert len(guards) == 16, len(guards)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]
    for address, word in guards:
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        assert struct.unpack_from('<I', data, offset + address - start)[0] == word, hex(address)
    print('PASS the listed instructions are the player\'s')
BROKEN = {
    'the messages stay on the heap': ('if (i == sizeof makers / sizeof makers[0]) return heap_new(size);', 'return heap_new(size);'),
    'delete does not know the pool': ('if (at >= sizeof pool.slot) { heap_delete(memory); return; }', 'if (at + 1 > 0) { heap_delete(memory); return; }'),
    'a slot is lost': ('+ 0x10000u + i + 1u, 1, __ATOMIC_ACQ_REL', '+ 0x10000u + pool.next[i], 1, __ATOMIC_ACQ_REL'),
    'every size fits': ('if (size > XZ_MESSAGE_SLOT) return heap_new(size);', ''),
}
FLAGS = ['gcc', '-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-DXZ_MESSAGE_POOL_NO_RUNTIME', '-pthread', '-I' + str(root)]
SANITIZERS = {'address': ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], 'thread': ['-fsanitize=thread']}
with tempfile.TemporaryDirectory(prefix='xz-message-pool-') as folder:
    folder = Path(folder)
    lines = [f'{a:x} {w:x}' for a, w in guards] + ['4b563c 2b111110', '4b598c 2b222220']
    (folder / 'words').write_text('\n'.join(lines) + '\n')

    def run(name, source, kind, extra=()):
        tree = folder / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'message_pool.c').write_text(source, encoding='utf-8')
        for file in ('message_pool.h', 'recorder_ring.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_message_pool.c', tree / 'tests')
        subprocess.run([*FLAGS, *extra, *SANITIZERS[kind], str(tree / 'tests/test_message_pool.c'), '-o', str(tree / 'test')], check=True)
        command = [str(tree / 'test'), str(folder / 'words')]
        if kind == 'thread' and shutil.which('setarch'):
            command = ['setarch', os.uname().machine, '-R', *command]
        return subprocess.run(command, capture_output=True, text=True, timeout=300)

    for kind in SANITIZERS:
        done = run('good-' + kind, text, kind)
        print(done.stdout.strip())
        if done.returncode:
            raise SystemExit(done.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), 'address', ['-w']).returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
build = (root / 'build.py').read_text(encoding='utf-8')
service = (root / 'network/service.c').read_text(encoding='utf-8')
assert '"message_pool.c"' in build and 'xz_message_pool_service();' in service, 'not linked into the runtime, or never called'
print('PASS linked and served')
