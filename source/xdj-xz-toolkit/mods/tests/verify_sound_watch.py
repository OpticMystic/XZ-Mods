"""The player's sound starts again when its DMA channel has stopped (sound_watch.c). Host test with ASan/UBSan on a model
of the kernel's streams and of stock's audio thread; broken copies must fail. With --kernel VMLINUX, the ioctl numbers are
looked up in the unit's own kernel.

  python tests/verify_sound_watch.py [--kernel VMLINUX.elf]"""
import argparse, shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--kernel', type=Path)
args = parser.parse_args()
text = (root / 'sound_watch.c').read_text(encoding='utf-8')
if args.kernel:
    data = args.kernel.read_bytes()
    for number, name in ((0xc0844123, 'SYNC_PTR'), (0xc25c4110, 'HW_REFINE'), (0xc0684113, 'SW_PARAMS')):
        assert number.to_bytes(4, 'little') in data, f'SNDRV_PCM_IOCTL_{name} has another size in this kernel'
    print("PASS the unit's kernel knows the ioctls with these structures' sizes")
BROKEN = {
    'takes the streams that are open so far': (' || state != XZ_SOUND_RUNNING) return w->streams = 0;', ') return w->streams = 0;'),
    'does not look them up again': ('pass < 2;', 'pass < 1;'),
    'never restarts': ('if (stopped < 0) return 0;', 'return 0;'),
    'does not drop': ('(void)ops->drop(context, i);', ';'),
    'goes on in the middle of a block': ('(void)ops->renew(context, i);', ';'),
    'leaves a refused stream alone': ('(state == XZ_SOUND_SETUP || state == XZ_SOUND_OPEN)) (void)ops->renew', 'state == XZ_SOUND_SETUP) (void)ops->renew'),
    'does not try again after a refusal': (' || state == XZ_SOUND_OPEN;', ';'),
    'prepares at once': ('ops->nap(context, 1);', ';'),
    'prepares each stream': ('&& state == XZ_SOUND_SETUP) (void)ops->prepare', ') (void)ops->prepare'),
    'tries once only': ('stopped = 0;\n    }', '}'),
    'only looks at the first stream': ('stopped = (int)i;', 'if (!i) stopped = 0;'),
    'takes a start for a stop': ('if (state != XZ_SOUND_RUNNING) {', 'if (state < XZ_SOUND_PREPARED) {'),
    'takes a late interrupt of a long ring for a stop': ('(w->stream[i].still_ms ? w->stream[i].still_ms : XZ_SOUND_STILL_MS)', 'XZ_SOUND_STILL_MS'),
    'gives every stream the long wait': ('(w->stream[i].still_ms ? w->stream[i].still_ms : XZ_SOUND_STILL_MS)', '15u'),
    'forgets the ring in the wait': ('return ring + 3u > XZ_SOUND_STILL_MS ? ring + 3u : XZ_SOUND_STILL_MS;', 'return XZ_SOUND_STILL_MS;'),
    'forgets that it moved': ('            w->stream[i].moved_at = now;\n', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-sound-watch-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'sound_watch.c').write_text(source, encoding='utf-8')
        for file in ('sound_watch.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_sound_watch.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_sound_watch.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test')], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert '"sound_watch.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_sound_watch_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
# The unit's half, which no host runs: a stream is set up again with the periods it had, whatever its ring, and block_order.c is told.
for part in ('{PERIODS, open_stream[i].known}', 'ring % 64u || ring < 128u || ring > 255u * 64u) return 0;', 'xz_block_ring_known(open_stream[i].file, open_stream[i].known)',
             'xz_sound_watch_still_ms(open_stream[i].known, 64u, 44100u)'):
    assert text.count(part) == 1, part
print('PASS linked and started')
