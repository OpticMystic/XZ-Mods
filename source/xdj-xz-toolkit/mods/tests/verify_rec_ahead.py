"""While MASTER REC records, the allocation table ahead of the recording is kept in memory (rec_ahead.c). Host test with ASan/UBSan
against a recorder and a kernel of its own on the tables of the two drives it was made for; broken copies must fail.

  python tests/verify_rec_ahead.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'rec_ahead.c').read_text(encoding='utf-8')
BROKEN = {
    'reads nothing ahead': ('    while (budget && !a->all_read && a->free_ahead < want) {', '    while (0) {'),
    'stops at the first used cluster': ('{ a->used_run++; continue; }', '{ a->used_run++; a->read_to += i; return 0; }'),
    'used clusters count as room': ('{ a->used_run++; continue; }', '{ a->used_run++; a->free_ahead++; continue; }'),
    'the top four bits count': ('if (le32_at(piece + (size_t)i * 4u) & 0x0fffffffu) { a->used_run++; continue; }', 'if (le32_at(piece + (size_t)i * 4u)) { a->used_run++; continue; }'),
    'a sector a read': ('        uint32_t n = PIECE / 4u;\n        if (n > all - (uint32_t)(a->read_to - a->front)) n', '        uint32_t n = 128u;\n        if (n > all - (uint32_t)(a->read_to - a->front)) n'),
    'not round the end': ('return 2u + (uint32_t)(((uint64_t)(a->origin - 2u) + place) % clusters_all(a)); }', 'return a->origin + (uint32_t)place; }'),
    'for ever on a full stick': ("        if (a->read_to - a->front >= all) { a->all_read = 1; break; }\n", ''),
    'no bound on what is held': ('        if ((a->read_to - a->front) * 4u >= most) { a->capped = 1; break; }\n', ''),
    'in a hurry for what it will not read': ('return !a->all_read && !a->capped && a->free_ahead < soon; }', 'return a->free_ahead < soon; }'),
    'never in a hurry': ('return !a->all_read && !a->capped && a->free_ahead < soon; }', 'return 0; }'),
    'more than its turn': ('        budget -= budget < (uint64_t)n * 4u ? budget : (uint64_t)n * 4u;\n        if (pause && budget) pause(context);\n    }\n    /* What is held, again',
                           '        if (pause && budget) pause(context);\n    }\n    /* What is held, again'),
    'nothing read again': ('    while (budget && a->read_to > a->front) {', '    while (0) {'),
    'the count is never put right': ('{ a->free_ahead = a->again_free; a->again_at = a->front; a->again_free = 0; break; }', '{ a->again_at = a->front; a->again_free = 0; break; }'),
    'what the recorder took still counts': ('        a->free_ahead -= clusters < a->free_ahead ? clusters : a->free_ahead;\n', ''),
    'a recorder beyond what was read is not seen': ('        if (a->read_to > a->front || a->front) a->late++;\n        a->read_to = a->again_at = place; a->free_ahead = a->again_free = 0;',
                                                    '        a->again_free = 0;'),
    'all of it again in a hurry': ('    if (budget > (1u << 20)) budget = 1u << 20;\n', ''),
    'reads of the stick are not counted': ('        if (XZ_REC_AHEAD_READS(context) > before) a->again_from_stick++;\n', ''),
    'an unreadable table is no error': ('        n = entries(a, fd, a->read_to, n, piece);\n        if (!n) return -1;', '        n = entries(a, fd, a->read_to, n, piece);\n        if (!n) return 0;'),
}
with tempfile.TemporaryDirectory(prefix='xz-rec-ahead-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'rec_ahead.c').write_text(source, encoding='utf-8')
        for file in ('rec_ahead.h', 'stick_first.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_rec_ahead.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_rec_ahead.c'), '-o', str(tree / 'test')], check=True)
        work = tree / 'work'
        work.mkdir()
        try:
            return subprocess.run([str(tree / 'test')], cwd=work, capture_output=True, text=True, timeout=120).returncode
        except subprocess.TimeoutExpired:
            return 124  # a copy that never ends has failed
        finally:
            shutil.rmtree(work, ignore_errors=True)  # the tables are 15 MB each
    good = run('good', text)
    if good:
        raise SystemExit('the test fails on the source as it is')
    print('PASS no cluster of a recording is searched for through table that was not read ahead')
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w') == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
# The unit's part: read only, nothing mapped, nothing given back, no lock of the file system; idle unless in a hurry.
runtime = text[text.index('#else\n#include "runtime.h"'):]
assert 'O_RDONLY | O_CLOEXEC' in runtime and 'O_WRONLY' not in text and 'O_RDWR' not in text and 'pwrite' not in text and 'write(' not in runtime
for never in ('mmap', 'munmap', 'mlock', 'posix_fadvise', 'fsync', 'unlink', 'sscanf('):
    assert never not in text, never
assert 'io_class(urgent ? 1 << 13 | 7 : 3 << 13);' in runtime and runtime.count('io_class(0);') == 1
assert 'xz_rec_ahead_urgent(a, URGENT_S * a_second)' in runtime and '#define URGENT_S 45u' in runtime and '#define AHEAD_S 600u' in runtime
assert '#define TICK_BYTES (1u << 20)' in runtime and '#define MOST_BYTES (192u << 20)' in runtime and '#define PIECE (128u << 10)' in text
assert 'if (!ioctl(fd, FIBMAP, &block) && block && (uint32_t)block >= fat->data) {' in runtime, 'beyond 1 TiB the sector is a negative int'
assert '"rec_ahead.c"' in (root / 'build.py').read_text(encoding='utf-8')
service = (root / 'network/service.c').read_text(encoding='utf-8')
assert 'if(xz_rec_ahead_service)xz_rec_ahead_service();' in service and 'extern void xz_rec_ahead_service(void) __attribute__((weak));' in service
print('PASS the unit only reads, maps and frees nothing, hurries only within 45 s; linked and started')
