"""An unfinished MASTER REC recording is kept before the player erases it (rec_rescue.c). Host test with ASan/UBSan, broken
copies that must fail, and, with --firmware RBP, the instructions the hook relies on compared with the player of firmware 1.26.
The same module against the player's own recorder: tests/stock_rec_harness.c (qemu-arm).

  python tests/verify_rec_rescue.py [--firmware RBP]"""
import argparse, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'rec_rescue.c').read_text(encoding='utf-8')
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def at(address, n):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return data[offset + address - start:offset + address - start + n]
    assert at(0x7e118, 8) == bytes([0xf8, 0x40, 0x2d, 0xe9, 0x90, 0x50, 0x80, 0xe2])        # createFile: push; add r5, r0, #0x90
    assert at(0x34c2ec, 8) == bytes([0xf0, 0x47, 0x2d, 0xe9, 0x00, 0x40, 0xa0, 0xe1])        # juce::String::toUTF8
    assert at(0x3d3028, 4) == b'w+\0\0' and at(0x7e218, 4) == struct.pack('<I', 0x3d3028)    # the mode createFile opens with
    assert at(0x7e124, 12) == struct.pack('<3I', 0xe1a00005, 0xeb0b386f, 0xe59f10e4)         # toUTF8(r5); ldr r1, =mode
    for line in ('{0xf8,0x40,0x2d,0xe9,0x90,0x50,0x80,0xe2}', '{0xf0,0x47,0x2d,0xe9,0x00,0x40,0xa0,0xe1}'):
        assert line in text, line
    assert 'rec_create_guard[8]={0xf8,0x40,0x2d,0xe9,0x90,0x50,0x80,0xe2}' in (root / 'runtime.c').read_text(encoding='utf-8')
    print("PASS the hooked function is the player's createFile: it opens the path at +0x90 with \"w+\"")
BROKEN = {
    'written over a file that is there': ('        if (!lstat(to, &taken)) continue;', '        (void)taken;'),
    'the header is left as it was': ('    if (!memcmp(right, header, sizeof right)) return 0;', '    if (right[0]) return 0;'),
    'a file without audio is moved': ('is.st_size <= (off_t)XZ_REC_HEADER) return 0;', 'is.st_size < 0) return 0;'),
    'any file of that name is moved': ('        if (repaired < 0) return 0;', ''),
    'the claim is not asked': ('    if (claim && !claim(context)) return 0;\n', ''),
    'another file under the name is taken': ('    if (claim && !claim(context)) return 0;\n    if (!same(leftover, &is)) return 0;\n', '    if (claim && !claim(context)) return 0;\n'),
    'the header is changed before the claim': ('    if (claim && !claim(context)) return 0;\n    if (!same(leftover, &is)) return 0;\n    int fd = open(leftover, O_RDWR | O_NOFOLLOW | O_CLOEXEC);\n',
                                               '    int fd = open(leftover, O_RDWR | O_NOFOLLOW | O_CLOEXEC);\n    if (fd >= 0) xz_rec_header_repair(fd, (uint64_t)is.st_size);\n    if (claim && !claim(context)) { if (fd >= 0) close(fd); return 0; }\n'),
    'half a frame is counted': ('uint64_t data = (bytes - XZ_REC_HEADER) & ~(uint64_t)3;', 'uint64_t data = (bytes - XZ_REC_HEADER);'),
}
with tempfile.TemporaryDirectory(prefix='xz-rec-rescue-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stick').mkdir()
        (tree / 'rec_rescue.c').write_text(source, encoding='utf-8')
        for file in ('rec_rescue.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_rec_rescue.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-DXZ_REC_RESCUE_NO_RUNTIME', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_rec_rescue.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(tree / 'stick')], capture_output=True, text=True, timeout=120)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"rec_rescue.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_rec_rescue_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
print('PASS linked and started')
