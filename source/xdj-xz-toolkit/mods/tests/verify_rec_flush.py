"""While MASTER REC runs the recording is made safe on the stick every ten seconds (rec_flush.c). Host test with ASan/UBSan,
and broken copies that must fail. With the player's own recorder: tests/stock_rec_harness.c with H_FLUSH_MS.

  python tests/verify_rec_flush.py"""
import shutil, subprocess, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'rec_flush.c').read_text(encoding='utf-8')
FLUSH_OPEN = 'int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC), result = 0;\n    struct stat is;\n    if (fd'
BROKEN = {
    'flushed at once when a file begins': ('.next_ms = now_ms + XZ_REC_FLUSH_EVERY_MS};', '.next_ms = now_ms};'),
    'no back-off on a slow stick': ('(f->slow ? XZ_REC_FLUSH_SLOW_EVERY_MS : XZ_REC_FLUSH_EVERY_MS)', 'XZ_REC_FLUSH_EVERY_MS'),
    'counted from when it was due': ('    f->next_ms = now_ms + (f->slow', '    f->next_ms = f->next_ms + (f->slow'),
    'the clock\'s wrap stops it': ('return (int32_t)(now_ms - f->next_ms) >= 0;', 'return now_ms >= f->next_ms;'),
    'the next file inherits the count': ('if (f->recording && (!recording || generation != f->generation)) {', 'if (f->recording && !recording) {'),
    'a lap is told at every look': ('    if (times <= told->times) return 0;', '    if (!times) return 0;'),
    'the next file is silent': ('    if (told->generation != generation) { told->generation = generation; told->times = 0; }', '    told->generation = generation;'),
    'the handle is kept': ('    else if (fsync(fd)) result = -errno;\n    close(fd);', '    else if (fsync(fd)) result = -errno;'),
    'a link is followed': (FLUSH_OPEN, FLUSH_OPEN.replace('O_NOFOLLOW | ', '')),
    'opened for writing': (FLUSH_OPEN, FLUSH_OPEN.replace('O_RDONLY', 'O_RDWR')),
    'no pieces': ('    if (!p->left) return 0;\n    *from', '    return 0;\n    *from'),
    'a piece twice the size': ('*bytes = (uint32_t)(p->done + XZ_REC_PIECE - *from);', '*bytes = (uint32_t)(p->done + 2 * XZ_REC_PIECE - *from);'),
    'the header goes with the first piece': ('*from = p->done ? p->done : 4096u;', '*from = p->done;'),
    'the open piece is written': ('const uint64_t whole = size / XZ_REC_PIECE * XZ_REC_PIECE;', 'const uint64_t whole = (size + XZ_REC_PIECE - 1) / XZ_REC_PIECE * XZ_REC_PIECE;'),
    'the next file is not begun again': ('    if (size < p->done) p->done = 0;', '    if (size < p->done) return 0;'),
    'the flush does not wait for the pieces': ('return !hold && (p->off || !p->left);', 'return !hold;'),
    'the flush waits for ever': ('    if (now_ms - f->next_ms >= XZ_REC_FLUSH_LATE_MS) return 1;\n', ''),
    'the flush does not wait for a deck': ('return !hold && (p->off', 'return (p->off'),
    'decks that jump for ever hold it for ever': ('return p->holding = wanted && p->held_ms < XZ_REC_HOLD_MS;', 'return p->holding = wanted;'),
    'no deck is let first': ('return p->holding = wanted && p->held_ms < XZ_REC_HOLD_MS;', 'return p->holding = 0;'),
    'time that was not waited counts': ('    if (p->holding) p->held_ms +=', '    p->held_ms +='),
    'the time is not given back': ('    p->held_ms = 0;\n', ''),
    'exFAT is asked': ('else if (XZ_REC_FS(fd) == 0x65735546) result = -EOPNOTSUPP;', ''),
    'a refused piece counts': ('if (!result) { p->done', 'if (1) { p->done'),
    'the handle of a piece is kept': ('p->pieces++; result = 1; }\n    }\n    close(fd);', 'p->pieces++; result = 1; }\n    }'),
    'a cut path is used': ('return n > 0 && (unsigned long)n < size ? 0 : -1;', 'return n > 0 ? 0 : -1;'),
}
with tempfile.TemporaryDirectory(prefix='xz-rec-flush-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stick').mkdir()
        (tree / 'rec_flush.c').write_text(source, encoding='utf-8')
        for file in ('rec_flush.h', 'recorder_state.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_rec_flush.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-DXZ_REC_FLUSH_NO_RUNTIME', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_rec_flush.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(tree / 'stick')], capture_output=True, text=True, timeout=20)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    def broken(item):
        index, (name, (old, new)) = item
        assert text.count(old) == 1, name
        return name, run(f'broken-{index}', text.replace(old, new), '-w').returncode
    with ThreadPoolExecutor(4) as pool: # small programs: a compiler each
        for name, code in pool.map(broken, enumerate(BROKEN.items())):
            if code == 0:
                raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"rec_flush.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_rec_flush_service)xz_rec_flush_service()' in (root / 'network/service.c').read_text(encoding='utf-8')
# The ring is watched on the service's tick, never by the thread that calls fsync (it stands still with the stick).
flusher = text.split('static void *flusher(void *unused)')[1].split('static void watch_ring(void)')[0]
service = text.split('void xz_rec_flush_service(void)')[1]
assert 'xz_recorder_lapped' not in flusher and 'xz_rec_lap_tell' not in flusher
assert service.index('watch_ring();') < service.index('if (started) return;')
watch = text.split('static void watch_ring(void)')[1].split('void xz_rec_flush_service(void)')[0]
assert 'fsync' not in watch and 'open(' not in watch and 'xz_rec_flush_file' not in watch
print('PASS the ring is watched on every service tick, by a thread that does not touch the stick')
# What it asks is there, and the audio thread is not asked to do anything for it.
assert 'int xz_oc_stems_out(void){return __atomic_load_n(&onair_out,__ATOMIC_RELAXED)>0;}' in (root / 'audio/overcue_stream.c').read_text(encoding='utf-8')
assert flusher.index('xz_rec_hold(&pieces') < flusher.index('rest = pace(&pieces') < flusher.index('xz_rec_held(&pieces);')
print('PASS linked and started')
