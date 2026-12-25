"""DECK 3/4 real-time threads and the stick: no open, stat or close of a stick file on them, and the background loader
on the worker cores. Real players, loader and RAM copy service with their own threads, fake transport. Then the USB
transport's own test (its underrun ramp among the rest) over fake usbfs. Source only: no firmware, no device. Each rule
is also broken in a copy of the source, and the test must then fail.

Windows: python tests/verify_deck34_rt_io.py --out <scratch> [--sanitizer address,undefined|thread]
Linux: the same. Everything it builds and writes stays under --out.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--sanitizer', default='address,undefined')
args = parser.parse_args()
out = args.out.resolve()
(out / 'tmp').mkdir(parents=True, exist_ok=True)


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


def run(label, command, check=True):
    if args.sanitizer == 'thread' and command[0].startswith(linux(out) + '/'):
        command = ['setarch', '-R', *command]
    if os.name == 'nt':
        command = ['wsl', '-d', 'Ubuntu', '--cd', linux(out), '--exec', 'env', 'TMPDIR=' + linux(out / 'tmp'), *command]
    result = subprocess.run(command, cwd=out, capture_output=True, timeout=300)
    (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
    if check:
        print(label, result.returncode, flush=True)
        if result.returncode:
            raise SystemExit((result.stdout + result.stderr).decode(errors='replace')[-8000:])
    return result


flags = ['gcc', '-O1', '-g', '-std=c11', '-Wall', '-Wextra', '-Werror', '-UNDEBUG', '-Wno-misleading-indentation',
         '-pthread', '-fno-sanitize-recover=all', '-fsanitize=' + args.sanitizer, '-DXZ_XP_TEST_RENDER_HOOK',
         '-I' + linux(ROOT / 'ram'), '-I' + linux(ROOT), '-I' + linux(ROOT / 'audio')]
if args.sanitizer == 'thread':
    flags += ['-fno-pie', '-no-pie']
wraps = ['-Wl,--wrap=' + name for name in ('fstat', 'fstat64', 'close', 'fclose', 'fopen', 'fopen64')]
wav = out / 'reference.wav'
with wave.open(str(wav), 'wb') as f:
    f.setparams((2, 2, 44100, 0, 'NONE', 'not compressed'))
    f.writeframes(b''.join(struct.pack('<hh', *[round(12000 * math.sin(2 * math.pi * hz * n / 44100)) for hz in (220, 337)])
                           for n in range(44100 * 14)))

SOURCES = ['extra_player.c', 'xz_thread.c', 'ram/budget.c', 'ram/cache.c', 'ram/file.c', 'ram/extra.c', 'audio/stem_media.c',
           'audio/stem_mp3.c', 'audio/stem_decode.c', 'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c',
           'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'tests/test_deck34_rt_io.c']


def compiled(name, source=None, tag=''):
    obj = out / (tag + name.replace('/', '_') + '.o')
    # A mutated copy is compiled as if it stood where the original does: its quoted includes are found there.
    command = flags + ['-c', '-iquote', linux((ROOT / name).parent), linux(source or ROOT / name), '-o', linux(obj)]
    run('compile-' + obj.stem, command)
    return linux(obj)


with ThreadPoolExecutor(4) as pool:
    objects = dict(zip(SOURCES, pool.map(compiled, SOURCES)))


def test(label, replaced, check=True):
    fixture = out / label
    (fixture / 'anlz').mkdir(parents=True, exist_ok=True)
    binary = out / ('test-' + label)
    run('link-' + label, flags + [*{**objects, **replaced}.values(), *wraps, '-lm', '-o', linux(binary)])
    return run(label, [linux(binary), linux(fixture), linux(wav)], check)


print(test('deck34-rt-io', {}).stdout.decode(), end='')
for label, name, whole, broken, expected in (
        ('unpinned-loader', 'extra_player.c', 'XZ_WORKER_CREATE(&p->loader_thread, loader_worker, p)',
         'pthread_create(&p->loader_thread, NULL, loader_worker, p)', b'CPU_EQUAL'),
        ('stat-in-bind', 'ram/extra.c', 'xz_stem_media_source_identity(media, &s->original);',
         'int fd = -1; (void)xz_stem_media_source_snapshot(media, &s->original, &fd); close_owned(&fd);', b'on_deck_thread')):
    text = (ROOT / name).read_text(encoding='utf-8')
    if text.count(whole) != 1:
        raise SystemExit('mutation target not found exactly once: ' + whole)
    copy = out / (label + '.c')
    copy.write_text(text.replace(whole, broken), encoding='utf-8', newline='')
    result = test(label, {name: compiled(name, copy, label + '-')}, check=False)
    if result.returncode == 0 or expected not in result.stderr:
        raise SystemExit(label + ' did not fail as it must:\n' + result.stderr.decode(errors='replace')[-4000:])
    print('PASS broken on purpose and caught: ' + label)
run('link-usb-transport', flags + [linux(ROOT / 'audio/usb_transport/tests/test_usb_transport.c'), '-lm',
                                   '-o', linux(out / 'test-usb-transport')])
print(run('usb-transport', [linux(out / 'test-usb-transport')]).stdout.decode(), end='')
print('PASS verify_deck34_rt_io', flush=True)
