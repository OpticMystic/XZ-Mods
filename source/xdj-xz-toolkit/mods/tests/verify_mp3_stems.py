"""MP3 tracks and their stems on DECK 3/4: what a load reads from the stick, who has the stick meanwhile, what the stem
workers do when there is nothing to do, whose stems the pool takes, and what stays in /dev/shm.

- An MP3 is read once to open it, and not again while it is open (test_mp3_index.c), by its stems either (test_stem_worker.c align).
- A load has the stick from its first read to its last, and no longer (test_load_claim.c, ram/test_budget.c).
- A stem worker that waits is woken, it does not look every millisecond (test_stem_worker.c wakeups).
- Stems in use on DECK 3/4 are not taken by deck 1 or 2 (test_stem_worker.c evict).
- A RAM file is emptied when nothing reads it any more (ram/test_runtime.c --leak, ram/test_file.c).

Each rule is also broken in a copy of the source, and its test must then fail. Source only: no firmware, no device. Linux, ffmpeg.

    python tests/verify_mp3_stems.py --out <scratch> [--sanitizer address,undefined|thread]
"""
import argparse
import array
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import random
import subprocess
import sys
import time
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from verify_extra_stems import add, bundle, SUPPRESSED  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--sanitizer', default='address,undefined')
args = parser.parse_args()
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=True)
seconds = {}


def run(label, command, check=True):
    if args.sanitizer == 'thread' and command[0].startswith(str(out) + '/'):
        command = ['setarch', '-R', *command]
    # decoder_on (ram/runtime.c) asks about a descriptor its owner may be closing, and either answer is right.
    (out / 'suppressed').write_text(SUPPRESSED + 'race:decoder_on\n')
    started = time.monotonic()
    result = subprocess.run(command, cwd=out, capture_output=True, timeout=300,
                            env=dict(os.environ, TSAN_OPTIONS=f"suppressions={out / 'suppressed'}"))
    seconds[label] = time.monotonic() - started
    (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
    if check and result.returncode:
        raise SystemExit(label + ' failed:\n' + (result.stdout + result.stderr).decode(errors='replace')[-8000:])
    return result


def ffmpeg(label, *options, **more):
    subprocess.run(['ffmpeg', '-y', '-v', 'error', *map(str, options)], check=True, **more)


# ---- fixtures ----
SOUND = ("aevalsrc='0.3*sin(2*PI*(173*t+17*sin(0.7*t)))+0.05*(random(0)-0.5)|0.27*sin(2*PI*(281*t+23*sin(0.43*t)))+0.05*(random(1)-0.5)"
         "':s={rate}:d={length}")
LONG = 44100 * 50  # five store segments


def mp3(name, *options, rate=44100, length=50):
    path = out / name
    ffmpeg(name, '-f', 'lavfi', '-i', SOUND.format(rate=rate, length=length), '-c:a', 'libmp3lame', *options, path)
    return path


def make_mp3s():
    """With and without the tag that states the length, and the files a scan can stumble over."""
    with ThreadPoolExecutor(6) as pool:
        made = {name: pool.submit(mp3, name, *options, rate=rate, length=length) for name, options, rate, length in (
            ('tagged.mp3', ['-b:a', '320k'], 44100, 50), ('vbr.mp3', ['-q:a', '0'], 44100, 50),
            ('untagged.mp3', ['-b:a', '320k', '-write_xing', '0'], 44100, 50),
            ('untagged-vbr.mp3', ['-q:a', '3', '-write_xing', '0'], 44100, 50),
            ('other-rate.mp3', ['-b:a', '256k', '-write_xing', '0'], 48000, 20), ('mono.mp3', ['-b:a', '160k', '-ac', '1'], 44100, 50))}
        for one in made.values():
            one.result()
    plain, rng = (out / 'untagged.mp3').read_bytes(), random.Random(5)
    bare = plain[10 + sum(b << s for b, s in zip(plain[6:10], (21, 14, 7, 0))):] if plain[:3] == b'ID3' else plain
    art = 700_000
    header = b'ID3\x03\0\0' + bytes(art >> s & 127 for s in (21, 14, 7, 0))
    (out / 'artwork.mp3').write_bytes(header + bytes(art) + bare)
    cut = len(bare) // 2 + 77
    (out / 'damaged.mp3').write_bytes(bare[:cut] + rng.randbytes(9000).replace(b'\xff', b'\0') + bare[cut + 300:-131])
    (out / 'two-rates.mp3').write_bytes(bare[:len(bare) // 3] + (out / 'other-rate.mp3').read_bytes()[45:] + bare[len(bare) // 3:])
    (out / 'short.mp3').write_bytes(bare[:1045 * 4])
    return [str(out / n) for n in ('tagged.mp3', 'vbr.mp3', 'untagged.mp3', 'untagged-vbr.mp3', 'artwork.mp3', 'damaged.mp3',
                                   'two-rates.mp3', 'short.mp3')]


def make_set():
    """An MP3 of noise and a prepared set made from its decode, as verify_extra_stems.py makes its short one."""
    root, rng = out / 'stick', random.Random(34)
    if (root / 'CDJMODS/index.json').exists():
        return root
    track = root / 'Contents/a/full.mp3'
    track.parent.mkdir(parents=True, exist_ok=True)

    def noise():
        part = array.array('h')
        part.frombytes(rng.randbytes(LONG * 4))
        return array.array('h', (v >> 3 for v in part))
    ffmpeg('set', '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', 'pipe:0', '-c:a', 'libmp3lame', '-b:a', '320k', track, input=noise().tobytes())
    full = array.array('h')
    full.frombytes(subprocess.run(['ffmpeg', '-v', 'error', '-i', str(track), '-f', 's16le', '-ar', '44100', '-ac', '2', 'pipe:1'],
                                  capture_output=True, check=True).stdout)
    quarter = array.array('h', (v >> 2 for v in full))
    bundle(root, (array.array('h', (f - 2 * q for f, q in zip(full, quarter))), quarter, quarter), name='full.mp3')
    return root


def make_wavs():
    for number in (1, 2):
        with wave.open(str(out / f'track-{number}.wav'), 'wb') as f:
            f.setparams((2, 2, 44100, 0, 'NONE', 'not compressed'))
            f.writeframes(random.Random(number).randbytes(44100 * 4 * 6))


# ---- builds ----
flags = ['gcc', '-O1', '-U_FORTIFY_SOURCE', '-g', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-UNDEBUG', '-Wno-misleading-indentation', '-pthread',
         '-fno-sanitize-recover=all', '-fsanitize=' + args.sanitizer, '-DXZ_XP_TEST_RENDER_HOOK', '-DXZ_OC_FLAT_FLOOR=3',
         '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', '-fno-pie', '-no-pie',
         '-I' + str(ROOT), '-I' + str(ROOT / 'audio'), '-I' + str(ROOT / 'ram')]
MEDIA = ['audio/stem_media.c', 'audio/stem_mp3.c', 'audio/stem_decode.c']
TESTS = {
    'index': (['tests/test_mp3_index.c', *MEDIA], ['fread']),
    'claim': (['tests/test_load_claim.c', *MEDIA, 'ram/budget.c', 'extra_player.c', 'xz_thread.c', 'key/keyshift.c', 'key/music.c',
               'key/control.c', 'deck_select.c', 'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c'],
              ['xz_stem_media_open_why', 'xz_stem_media_open_indexed', 'xz_stem_media_read']),
    'worker': (['tests/test_stem_worker.c', *MEDIA, 'extra_stems.c', 'audio/overcue_file.c', 'audio/overcue_stream.c', 'audio/stem_pool.c',
                'audio/foreign_stems.c', 'audio/vendor/miniz/miniz_tinfl.c', 'audio/vendor/sha256/sha256.c'], ['fread']),
    'budget': (['ram/test_budget.c', 'ram/budget.c'], []),
    'file': (['ram/test_file.c', 'ram/budget.c', 'ram/cache.c', *MEDIA], []),   # includes ram/file.c
    'runtime': (['ram/test_runtime.c', 'ram/budget.c', 'ram/cache.c'], []),     # includes ram/runtime.c
}
# label: test, its arguments' name, file, what it says, what it says broken, what the failing test must report
MUTANTS = {
    'scanned-three-times': ('index', '', 'audio/stem_media.c', 'int scanned = drmp3_scan(mp3, &scan);', 'int scanned = 0; (void)scan;', b'opening read the file'),
    'table-not-shared': ('index', '', 'audio/stem_media.c', 'if (!source->bytes) return NULL;\n    pthread', 'return NULL;\n    pthread', b'a second open read'),
    'aligned-from-a-scan': ('worker', 'align', 'audio/stem_media.c', 'if (!source->bytes) return NULL;\n    pthread', 'return NULL;\n    pthread', b'read < (size_t)file.st_size / 2'),
    'last-point-off': ('index', '', 'audio/vendor/dr_libs/dr_mp3.h', 'iCurrent - DRMP3_SEEK_LEADING_MP3_FRAMES, iEnd + 1', 'iCurrent - 1, iEnd + 1', b'seek table'),
    'loader-claims-nothing': ('claim', '', 'extra_player.c', ' stick_claim(&stick);\n', '\n', b'!atomic_load(&unclaimed)'),
    'claim-held-for-the-stems': ('claim', '', 'extra_player.c', ' stick_let_go(&stick); /* all is read', ' /* all is read', b'!atomic_load(&prepared_in_claim)'),
    'claim-never-ends': ('claim', '', 'ram/budget.c', 'if (!__atomic_load_n(&track_loads, __ATOMIC_ACQUIRE)) return 0;', '', b'prepared_in_claim'),
    'looks-every-millisecond': ('worker', 'wakeups', 'audio/overcue_stream.c', 'else worker_idle(s,&pace,IDLE_MS);\n            continue;', 'else worker_rest(s,&pace,1u);\n            continue;', b'playing <= 120'),
    'never-engaged': ('worker', 'evict', 'extra_stems.c', ' if (s) xz_oc_stream_engaged(s, on);', ' (void)s;', b'whole && s.store_class == 3'),
    'complete-copy-not-emptied': ('file', '', 'ram/file.c', 'if (ftruncate(f->fd, 0)) {}', 'if (!f->identity.bytes && ftruncate(f->fd, 0)) {}', b'!s.st_blocks'),
    'released-copy-not-emptied': ('runtime', '--leak', 'ram/runtime.c', '    if (ftruncate(fd, 0)) {}\n    close(fd);', '    close(fd);', b'stay in /dev/shm'),
    'emptied-under-the-decoder': ('runtime', '--leak', 'ram/runtime.c', 'if (!decoder_on(file - 1, decoder_fd)) {', 'if (!decoder_fd || !file || file) {', b'fixture+100000'),
}


def compiled(name, source=None, tag='', include=None):
    obj = out / (tag + name.replace('/', '_') + '.o')
    first = ['-I' + str(include), '-iquote', str((include / name).parent)] if include else []
    # A mutated copy is compiled as if it stood where the original does: its quoted includes are found there.
    run('compile-' + obj.stem, [flags[0], *first, *flags[1:], '-c', '-iquote', str((ROOT / name).parent), str(source or ROOT / name), '-o', str(obj)])
    return str(obj)


def linked(test, label, replaced):
    sources, wraps = TESTS[test]
    binary = out / ('test-' + label)
    run('link-' + label, flags + [*(replaced.get(s) or objects[s].result() for s in sources), *('-Wl,--wrap=' + w for w in wraps), '-lm', '-o', str(binary)])
    return binary


def arguments(test, mode):
    if test == 'index':
        return mp3s.result()
    if test == 'claim':
        wavs.result()
        return [str(out)]
    if test == 'worker':
        return [mode, str(stick.result())]
    if test == 'file':
        return [str(out / f'file-{time.monotonic_ns()}')]
    return [mode] if mode else []


def mutant(label):
    test, mode, name, whole, broken, expected = MUTANTS[label]
    raw = (ROOT / name).read_bytes().decode('utf-8').replace('\r\n', '\n')
    if raw.count(whole) != 1:
        raise SystemExit(f'{label}: mutation target not found exactly once: {whole}')
    folder = out / ('mutant-' + label)
    copy = folder / name
    copy.parent.mkdir(parents=True, exist_ok=True)
    copy.write_bytes(raw.replace(whole, broken).encode('utf-8'))
    # A file another one includes: that one is compiled again, from a copy beside the mutated one.
    unit = {'audio/vendor/dr_libs/dr_mp3.h': 'audio/stem_mp3.c', 'ram/file.c': 'ram/test_file.c', 'ram/runtime.c': 'ram/test_runtime.c'}.get(name, name)
    if unit != name:
        (folder / unit).write_bytes((ROOT / unit).read_bytes())
    replaced = {unit: compiled(unit, folder / unit, label + '-', folder)}
    result = run(label, [str(linked(test, label, replaced)), *arguments(test, mode)], check=False)
    if result.returncode == 0 or expected not in result.stderr:
        raise SystemExit(label + ' did not fail as it must:\n' + (result.stdout + result.stderr).decode(errors='replace')[-4000:])
    return 'PASS broken on purpose and caught: ' + label


def rule(test, mode=''):
    label = test + (mode and '-' + mode.strip('-'))
    result = run(label, [str(binaries[test].result()), *arguments(test, mode)])
    text = result.stdout.decode()
    if test == 'index':
        text += run('index-refuse', [str(binaries[test].result()), 'refuse', str(out / 'mono.mp3')]).stdout.decode()
    if test == 'worker':
        text = ''.join('  ' + line + '\n' for line in result.stderr.decode().splitlines()) + text
    return text


with ThreadPoolExecutor(min(8, os.cpu_count() or 2)) as makers, ThreadPoolExecutor(6) as runners:
    mp3s, stick, wavs = makers.submit(make_mp3s), makers.submit(make_set), makers.submit(make_wavs)
    objects = {name: makers.submit(compiled, name) for name in dict.fromkeys(s for sources, _ in TESTS.values() for s in sources)}
    binaries = {test: runners.submit(linked, test, test, {}) for test in TESTS}
    rules = [runners.submit(rule, *one) for one in (('index',), ('claim',), ('worker', 'align'), ('worker', 'evict'), ('budget',),
                                                    ('file',), ('runtime', '--leak'))]
    broken = [runners.submit(mutant, label) for label in MUTANTS if label != 'looks-every-millisecond']
    for one in [*rules, *broken]:
        print(one.result().rstrip(), flush=True)
    # The ones that count wake-ups, when the machine is otherwise quiet.
    print(rule('worker', 'wakeups').rstrip(), flush=True)
    print(mutant('looks-every-millisecond'), flush=True)
print('slowest: ' + ', '.join(f'{k} {v:.0f} s' for k, v in sorted(seconds.items(), key=lambda i: -i[1])[:8]))
print('PASS verify_mp3_stems', flush=True)
