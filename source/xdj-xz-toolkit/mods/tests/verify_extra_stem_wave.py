"""The STEMS waveform of DECK 3/4 through the real runtime and its worker's reader, on host, ARM and with sanitizers.
Compiles own C; no native, device or network operations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
args = parser.parse_args()
args.out.mkdir(parents=True, exist_ok=True)


def linux(path):
    value = str(path.resolve()).replace('\\', '/')
    return '/mnt/' + value[0].lower() + value[2:] if os.name == 'nt' else value


def run(command):
    prefix = ['wsl', '-d', 'Ubuntu', '--exec', 'env', 'TMPDIR=' + linux(args.out)] if os.name == 'nt' else []
    result = subprocess.run(prefix + command, text=True, capture_output=True)
    transcript.append({'command': prefix + command, 'exit_code': result.returncode, 'output': result.stdout + result.stderr})
    if result.returncode:
        raise RuntimeError(result.stdout + result.stderr)
    return result


units = ['shell/' + name for name in SHELL_SOURCES] + [
    'shell_runtime_core.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'shell_mysettings.c',
    'my_settings.c', 'shell_utility.c', 'shell_analysis.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
    'ui/ui.c', 'ui/layered_wave.c', 'ui/layered_wave_source.c', 'shell_model.c', 'key/native_browse.c', 'recorder_poll.c', 'recorder_state_stub.c']
units = list(dict.fromkeys((root / unit).resolve().relative_to(root).as_posix() for unit in units))
sources = [root / 'tests/test_extra_stem_wave.c', *(root / unit for unit in units)]
inputs = [*sources, root / 'shell_runtime.c', root / 'shell_pipeline.h', root / 'shell_runtime.h', root / 'shell/shell.h']
before = {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
transcript = []
try:
    for name, compiler, runner, extra in [
            ('host', 'gcc', [], []),
            ('arm', 'arm-linux-gnueabi-gcc', ['qemu-arm', '-L', '/usr/arm-linux-gnueabi'],
             ['-march=armv7-a', '-mfpu=vfpv3-d16', '-mfloat-abi=softfp']),
            ('asan', 'gcc', ['env', 'ASAN_OPTIONS=detect_leaks=0:abort_on_error=1', 'UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1'],
             ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie'])]:
        binary = linux(args.out / name)
        shutil.rmtree(args.out / (name + '-usb'), ignore_errors=True)
        (args.out / (name + '-usb')).mkdir()
        run([compiler, '-std=c11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
             '-Wno-misleading-indentation', '-Wno-format-truncation', *extra, '-I' + linux(root), '-I' + linux(root / 'shell'),
             '-Wl,--gc-sections', *map(linux, sources), '-pthread', '-ldl', '-lm', '-o', binary])
        print(name + ': ' + run([*runner, binary, linux(args.out / (name + '-usb'))]).stdout.strip(), flush=True)
finally:
    after = {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
    (args.out / 'receipt.json').write_text(json.dumps({'sources': before, 'source_unchanged': before == after,
        'commands': transcript, 'hardware_contacted': False}, indent=2) + '\n', encoding='utf-8')
assert before == after, 'Source changed during verification'
