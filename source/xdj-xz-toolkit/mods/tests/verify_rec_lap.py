"""A lapped recorder ring is noticed (recorder_state.c): the whole of tests/test_recorder_state.c on a Linux host with
ASan/UBSan, and broken copies of the lap count that must fail. (verify_recorder.py runs the same test through WSL.)

  python tests/verify_rec_lap.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'recorder_state.c').read_text(encoding='utf-8')
BROKEN = {
    'never counted': ('                if (t->lap_ahead >= XZ126_REC_RING_FRAMES) {', '                if (t->lap_ahead >= 2 * (int64_t)XZ126_REC_RING_FRAMES) {'),
    'counted at every poll after it': ('                    t->lap_ahead = backlog;\n                } else if', '                } else if'),
    'what the writer took is not taken off': ('                t->lap_ahead += put - taken;', '                t->lap_ahead += put;'),
    'the next file inherits it': ('t->backlog_max = 0; t->lap_seen = 0; t->lapped = 0; t->lapped_at_ms = 0; }', 't->backlog_max = 0; }'),
    'the place moves with every lap': ('if (!t->lapped++) t->lapped_at_ms =', 't->lapped++; t->lapped_at_ms ='),
}
with tempfile.TemporaryDirectory(prefix='xz-rec-lap-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'recorder_state.c').write_text(source, encoding='utf-8')
        for file in ('recorder_state.h', 'runtime.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_recorder_state.c', tree / 'tests')
        subprocess.run(['gcc', '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', *extra, '-DXZ_RECORDER_STATE_NO_RUNTIME', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', str(tree / 'recorder_state.c'), str(tree / 'tests/test_recorder_state.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test')], capture_output=True, text=True, timeout=120)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
