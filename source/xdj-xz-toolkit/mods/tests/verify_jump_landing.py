"""DECK 3/4 jump landing: does a playing deck keep the beat through BEAT JUMP, hot cue recall, loop exit,
RELOOP/EXIT and SLIP return, with and without SYNC, while the unit's USB audio is in flight?

Usage: python mods/tests/verify_jump_landing.py --out DIR
Builds tests/test_jump_landing.c with gcc (AddressSanitizer + UndefinedBehaviorSanitizer), on Linux directly or
through WSL Ubuntu from Windows. The test reuses tests/test_sync_engine.c's fixtures: this script copies that file
as engine_body.h with its main renamed. The fixture set is the player's, with a 20 s 44.1 kHz track in place of
the 2 s one (SYNC has to settle before the jump). Pure host code with a fake transport; nothing touches a device.
"""
import argparse
import importlib.util
import math
import os
import struct
import subprocess
import wave
from pathlib import Path

MODS = Path(__file__).resolve().parents[1]
SOURCES = ['extra_player.c', 'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c', 'anlz_extra.c',
           'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'audio/stem_media.c',
           'audio/stem_mp3.c', 'audio/stem_decode.c', 'tests/test_jump_landing.c']

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
args = parser.parse_args()
out = args.out.resolve()
data = out / 'data'
data.mkdir(parents=True, exist_ok=True)


def host(path):
    if os.name != 'nt':
        return str(path)
    p = Path(path).resolve().as_posix()
    return '/mnt/' + p[0].lower() + p[2:]


spec = importlib.util.spec_from_file_location('fixtures', MODS / 'extra_player_fixtures.py')
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)
fixtures.fixtures(data)
rate = 44100
samples = [round(16384 * math.sin(2 * math.pi * 440 * n / rate)) for n in range(20 * rate)]
with wave.open(str(data / '44100.wav'), 'wb') as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(rate)
    w.writeframes(b''.join(struct.pack('<hh', v, v) for v in samples))

engine = (MODS / 'tests' / 'test_sync_engine.c').read_text(encoding='utf-8')
if engine.count('\nint main(int argc,char **argv){') != 1:
    raise RuntimeError('tests/test_sync_engine.c main not found exactly once')
include = out / 'include'
include.mkdir(exist_ok=True)
(include / 'engine_body.h').write_text(engine.replace('\nint main(int argc,char **argv){',
                                                      '\nint engine_main(int argc,char **argv){'),
                                       encoding='utf-8', newline='')
binary = out / 'jump-landing'
command = ['gcc', '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
           '-Wno-unused-function', '-DXZ_XP_TEST_RENDER_HOOK', '-pthread', '-fsanitize=address,undefined',
           '-fno-sanitize-recover=all', '-no-pie', '-I' + host(MODS), '-I' + host(MODS / 'tests'), '-I' + host(include),
           *(host(MODS / s) for s in SOURCES), '-lm', '-o', host(binary)]
prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
subprocess.run(prefix + command, check=True)
run = subprocess.run(prefix + [host(binary), host(data)], capture_output=True, text=True)
(out / 'jump-landing.log').write_text(run.stdout + run.stderr, encoding='utf-8')
print('\n'.join(line for line in run.stdout.splitlines() if line.startswith(('PASS', 'FAIL'))))
if run.returncode:
    raise SystemExit('jump landing test failed; see ' + str(out / 'jump-landing.log'))
