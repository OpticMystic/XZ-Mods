"""While MASTER REC runs the recording is made safe on the stick every ten seconds (rec_flush.c). Host test with ASan/UBSan,
and broken copies that must fail. With the player's own recorder: tests/stock_rec_harness.c with H_FLUSH_MS.

  python tests/verify_rec_flush.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'rec_flush.c').read_text(encoding='utf-8')
BROKEN = {
    'flushed at once when a file begins': ('.next_ms = now_ms + XZ_REC_FLUSH_EVERY_MS};', '.next_ms = now_ms};'),
    'no back-off on a slow stick': ('(f->slow ? XZ_REC_FLUSH_SLOW_EVERY_MS : XZ_REC_FLUSH_EVERY_MS)', 'XZ_REC_FLUSH_EVERY_MS'),
    'counted from when it was due': ('    f->next_ms = now_ms + (f->slow', '    f->next_ms = f->next_ms + (f->slow'),
    'the clock\'s wrap stops it': ('return (int32_t)(now_ms - f->next_ms) >= 0;', 'return now_ms >= f->next_ms;'),
    'the next file inherits the count': ('if (f->recording && (!recording || generation != f->generation)) {', 'if (f->recording && !recording) {'),
    'a lap is told at every look': ('    if (times <= told->times) return 0;', '    if (!times) return 0;'),
    'the next file is silent': ('    if (told->generation != generation) { told->generation = generation; told->times = 0; }', '    told->generation = generation;'),
    'the handle is kept': ('    close(fd);\n    return result;', '    return result;'),
    'a link is followed': ('O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC', 'O_RDONLY | O_NONBLOCK | O_CLOEXEC'),
    'opened for writing': ('O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC', 'O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC'),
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
print('PASS linked and started')
