"""Instant Doubles between DECK 1/2 and DECK 3/4 (manual p.65), both directions, on host, ASan/UBSan, TSan and ARM.

Usage: python mods/tests/verify_doubles.py --out FOLDER
test_doubles_player.c runs the real DECK 3/4 player, test_doubles_landing.c measures where its copy is heard against the
master, test_doubles_shell.c runs the real shell runtime against a stock deck. Needs gcc,
arm-linux-gnueabi-gcc and qemu-arm (WSL Ubuntu on Windows). Nothing touches a device.
"""
import argparse
import math
import struct
import wave
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--tsan-no-aslr', action='store_true', help='setarch -R for the TSan run, for hosts whose ASLR collides with its mapping')
parser.add_argument('--only', default='', help='run the jobs whose name (player-host, shell-asan, ...) contains this')
args = parser.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
sys.path[:0] = [str(root), str(root / 'shell')]
from extra_player_fixtures import fixtures  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402
data = args.out / 'data'
data.mkdir(exist_ok=True)
fixtures(data)
# The landing test needs room to play: the same set with a 20 s track.
long_data = args.out / 'data-long'
long_data.mkdir(exist_ok=True)
fixtures(long_data)
with wave.open(str(long_data / '44100.wav'), 'wb') as output:
    output.setnchannels(2)
    output.setsampwidth(2)
    output.setframerate(44100)
    output.writeframes(b''.join(struct.pack('<hh', v, v) for v in (round(16384 * math.sin(2 * math.pi * 440 * n / 44100)) for n in range(20 * 44100))))


def linux(path):
    value = str(Path(path).resolve()).replace('\\', '/')
    return '/mnt/' + value[0].lower() + value[2:] if os.name == 'nt' else value


def run(command):
    prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
    result = subprocess.run(prefix + command, text=True, capture_output=True, timeout=300)
    if result.returncode:
        raise RuntimeError(' '.join(command[-3:]) + '\n' + result.stdout + result.stderr)
    return result.stdout.strip()


PLAYER = ['extra_player.c', 'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c', 'anlz_extra.c', 'shell_analysis.c',
          'ui/layered_wave_source.c', 'ui/layered_wave.c', 'audio/stem_media.c', 'audio/stem_mp3.c', 'audio/stem_decode.c']
SHELL = ['shell_runtime_core.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'shell_mysettings.c',
         'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
         'ui/layered_wave_source.c', 'ui/layered_wave.c', *('shell/' + str(path) for path in SHELL_SOURCES)]
SANITIZE = {'host': [], 'arm': ['-mcpu=cortex-a9', '-mfpu=vfpv3', '-mfloat-abi=softfp'], 'asan': ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie'],
            'tsan': ['-fsanitize=thread', '-fno-pie', '-no-pie']}


def case(job):
    test, target = job
    prefix, runner = ('arm-linux-gnueabi-', ['qemu-arm', '-L', '/usr/arm-linux-gnueabi']) if target == 'arm' else ('', [])
    if target == 'tsan' and args.tsan_no_aslr:
        runner = ['setarch', '-R']
    flags = [prefix + 'gcc', '-std=c11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
             '-Wno-misleading-indentation', '-Wno-format-truncation', '-I' + linux(root), *SANITIZE[target]]
    obj, binary = linux(args.out / f'{test}-{target}.o'), linux(args.out / f'{test}-{target}')
    source = linux(root / f'tests/test_doubles_{test}.c')
    if test in ('player', 'landing'):
        wrap = ['-Wl,--wrap=xz_stem_media_read,--wrap=xz_stem_media_warm'] if test == 'landing' else []
        run([*flags, *wrap, '-DXZ_XP_TEST_RENDER_HOOK', source, *(linux(root / name) for name in PLAYER), '-pthread', '-lm', '-o', binary])
        return f'{test} {target}: ' + run([*runner, binary, linux(long_data if test == 'landing' else data)])
    run([*flags, '-c', source, '-o', obj])
    run([prefix + 'objcopy', '--remove-section=.init_array', '--remove-section=.fini_array', obj])
    run([*flags, '-Wl,--gc-sections', obj, *(linux(root / name) for name in SHELL), '-pthread', '-ldl', '-lm', '-o', binary])
    return f'{test} {target}: ' + run([*runner, binary])


jobs = [(test, t) for test in ('player', 'landing') for t in ('host', 'asan', 'tsan', 'arm')] + [('shell', t) for t in ('host', 'asan', 'arm')]
jobs = [job for job in jobs if args.only in '-'.join(job)]
with ThreadPoolExecutor(len(jobs)) as pool:
    for line in pool.map(case, jobs):
        print(line, flush=True)
print('PASS Instant Doubles between DECK 1/2 and DECK 3/4')
