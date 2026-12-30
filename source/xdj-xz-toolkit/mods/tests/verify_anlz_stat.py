"""The player's look for a track's analysis folder is answered without reading the folders beside it (anlz_stat.c). Host test
with ASan/UBSan; broken copies must fail. With the player's file, the instructions are read from it and its other calls counted.

  python tests/verify_anlz_stat.py [--firmware RBP]"""
import argparse, re, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'anlz_stat.c').read_text(encoding='utf-8')
words = [(int(a, 16), int(w, 16)) for a, w in re.findall(r'\{(0x[0-9a-f]{6})u, (0x[0-9a-f]{8})u\}', text)]
assert len(words) == 14, len(words)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def word_at(address):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from('<I', data, offset + address - start)[0]
    for address, word in words:
        assert word_at(address) == word, hex(address)
    target = lambda address, word: address + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4
    assert target(0x1486e8, word_at(0x1486e8)) == 0xfad0                      # the call is of the import that is changed
    assert int(re.search(r'#define XZ126_ANLZ_STAT_RETURN (0x[0-9a-f]+)u', (root / 'anlz_stat.h').read_text()).group(1), 16) == 0x1486e8 + 4
    rotate = lambda w: ((w & 0xff) >> 2 * (w >> 8 & 15) | (w & 0xff) << 32 - 2 * (w >> 8 & 15)) & 0xffffffff
    slot = 0xfad0 + 8 + rotate(word_at(0xfad0)) + rotate(word_at(0xfad4)) + (word_at(0xfad8) & 0xfff)
    assert slot == int(re.search(r'#define IMPORT_XSTAT (0x[0-9a-f]+)u', text).group(1), 16), hex(slot)
    kind, offset, start, _, size = next(l for l in loads if l[0] == 1 and l[2] <= 0x1486e8 < l[2] + l[4])
    code = struct.unpack_from('<%dI' % (size // 4), data, offset)
    calls = [start + i * 4 for i, word in enumerate(code) if word >> 24 == 0xeb and target(start + i * 4, word) == 0xfad0]
    assert len(calls) == 17 and calls.count(0x1486e8) == 1, [hex(c) for c in calls]
    # Between the call and the entry's last field nothing else of the 88 bytes is read: loads from sp are those two.
    loads_sp = [(a, w & 0xfff) for a in range(0x1486ec, 0x148898, 4) for w in [word_at(a)] if w & 0xfffff000 in (0xe59d0000, 0xe59d1000, 0xe59d2000, 0xe59d3000)]
    assert loads_sp == [(0x1486f4, 16), (0x148704, 44)], loads_sp
    print("PASS the listed instructions are the player's, the call is one of 17 of the changed import, and two words of the answer are read")
BROKEN = {
    'the name itself is asked': ('    memcpy(in, path, parent);\n    in[parent] = 0;\n', '    snprintf(in, sizeof in, "%s", path);\n'),
    'any file system': (' || host->fat(host->context, in, st) != 1', ''),
    'a file for the folder it is in': (' || (word_at(st, XZ_ANLZ_ST_MODE) & 0170000u) != 0040000u', ''),
    'any cluster size': ('cluster < 512u || cluster > (1u << 20) || (cluster & (cluster - 1u)) || ', ''),
    'the size of the folder it is in': ('    word_to(st, XZ_ANLZ_ST_SIZE, cluster);\n', ''),
    'its inode number': ('    word_to(st, XZ_ANLZ_ST_INO, 0);\n', ''),
    'errno of the way there': ('    memcpy(out, st, XZ_ANLZ_STAT_BYTES);\n    errno = was;\n', '    memcpy(out, st, XZ_ANLZ_STAT_BYTES);\n    errno = 0;\n'),
    'errno of a refusal': ('!= 0040000u) { errno = was; return 0; }', '!= 0040000u) return 0;'),
    'what is below an analysis folder': (' || !hex(s + 1, 8) || s[9]) return 0;', ' || !hex(s + 1, 8)) return 0;'),
    'any eight letters': ("if (*s != '/' || !hex(s + 1, 8) || s[9]) return 0;", "if (*s != '/' || strlen(s + 1) != 8) return 0;"),
    'any folder of the stick': ('|| strncmp(s, folder, sizeof folder - 1)) return 0;', ') return 0;\n    while (*s && strncmp(s, folder, sizeof folder - 1)) s++;'),
    'any mount': ("    if (*s < '0' || *s > '9' || s[1] != '/') return 0;\n    s += 2;\n", "    while (*s && *s != '/') s++;\n    if (!*s) return 0;\n    s++;\n"),
    'a guard less': ('{0x1486ecu, 0xe2507000u}, ', ''),
    'another place': ('#define IMPORT_XSTAT 0x4b5c18u', '#define IMPORT_XSTAT 0x4b5c58u'),
}
with tempfile.TemporaryDirectory(prefix='xz-anlz-stat-') as folder:
    folder = Path(folder)
    (folder / 'words').write_text(''.join(f'{a:x} {w:x}\n' for a, w in words))

    def run(name, source, *extra):
        tree = folder / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'anlz_stat.c').write_text(source, encoding='utf-8')
        for file in ('anlz_stat.h', 'runtime.h', 'clock_compat.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_anlz_stat.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_anlz_stat.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(folder / 'words')], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        broken = text.replace(old, new)
        if name == 'another place':  # nothing on a host writes there: the slot is held to the player's file above, and to this
            assert 'IMPORT_XSTAT 0x4b5c18u' in text and text.count('IMPORT_XSTAT') == 2
            continue
        if run(f'broken-{index}', broken, '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN) - 1} broken copies fail')
# The import: answered only for the call that returns into get_directory_entry, version 3, and not with the switch.
runtime = text[text.index('static int import_xstat('):]
runtime = runtime[:runtime.index('\n}')]
for part in ('(uint32_t)(uintptr_t)__builtin_return_address(0) == XZ126_ANLZ_STAT_RETURN', 'version == 3', '!__atomic_load_n(&switched_off',
             'return __xstat(version, path, out);'):
    assert runtime.count(part) == 1, part
start = text[text.index('int xz_anlz_stat_start(void)'):]
start = start[:start.index('\n}')]
assert start.index('if (xz126_anlz_stat_check(runtime_read, NULL)) return -1;') < start.index('(void)__xstat(3, "/", &here);') < start.index('__atomic_store_n((uint32_t *)IMPORT_XSTAT')
assert 'dlsym' not in text and 'RTLD_NEXT' not in text
assert '"anlz_stat.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_anlz_stat_start && !xz_anlz_stat_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
assert 'if(xz_anlz_stat_service)xz_anlz_stat_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS one import, checked before it is changed, bound before it is used; linked, started and served')
