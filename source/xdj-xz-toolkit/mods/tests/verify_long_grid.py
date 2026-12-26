"""Beat grids of long sets (past 4096 beats) in MODERN, through the real shell runtime, model and renderer.

    python verify_long_grid.py --out OUTDIR [--arch host|arm] [--runtime DIR]

host runs the test under ASan, UBSan and LeakSanitizer, then its threads part under TSan; arm runs both under qemu.
--runtime takes shell_runtime.c, shell_model.c and their headers from another mods folder (an older checkout, to
show that the test fails there). No firmware, device or app is touched.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--arch', choices=['host', 'arm'], default='host')
p.add_argument('--runtime', type=Path, default=here)
a = p.parse_args()
root = a.runtime.resolve()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []


def run(label, command, timeout=900):
    result = subprocess.run(prefix + command, capture_output=True, timeout=timeout)
    if result.returncode:
        print(label, 'exit', result.returncode, (result.stdout + result.stderr).decode(errors='replace')[-6000:])
        raise SystemExit(result.returncode if result.returncode > 0 else 1)
    return result.stdout.decode()


sys.path.insert(0, str(root / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402
test = here / 'tests/test_long_grid.c'
if root != here:  # the test includes ../shell_runtime.c: give it the other checkout's
    copy = out / 'test_long_grid.c'
    copy.write_text(test.read_text(encoding='utf-8').replace('#include "../', '#include "' + linux(root) + '/'), encoding='utf-8')
    test = copy
units = [test] + [root / name for name in (
    'shell_runtime_core.c', 'shell_model.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c',
    'shell_mysettings.c', 'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'pdb/pdb.c', 'onelib/onelib.c',
    'onelib/onelib_crypto.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'audio/native_reader.c')]
units += [root / 'shell' / name for name in SHELL_SOURCES]
flags = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections',
         '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation']


def build(name, cc, extra):
    objects = [out / f'{name}-{i}.o' for i in range(len(units))]
    with ThreadPoolExecutor(max_workers=8) as pool:
        list(pool.map(lambda i: run('compile ' + units[i].name, [cc, *flags, *extra, '-c', linux(units[i]), '-o', linux(objects[i])]),
                      range(len(units))))
    binary = out / name
    run('build ' + name, [cc, *flags, *extra, '-Wl,--gc-sections', *map(linux, objects), '-pthread', '-lm', '-ldl', '-o', linux(binary)])
    return linux(binary)


if a.arch == 'host':
    asan = build('long-grid-asan', 'gcc', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie'])
    environment = ['env', 'ASAN_OPTIONS=detect_leaks=1', 'UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1']
    print(run('asan', [*environment, asan]), end='')
    print(run('asan threads', [*environment, asan, 'threads']), end='')
    tsan = build('long-grid-tsan', 'gcc', ['-fsanitize=thread', '-fno-pie', '-no-pie'])
    # setarch -R: TSan needs fixed addresses.
    fixed = subprocess.run(prefix + ['sh', '-c', 'setarch "$(uname -m)" -R true'], capture_output=True)
    if fixed.returncode:
        print('SKIPPED: TSan needs the personality call, which this container refuses (the ASan runs above passed)')
        raise SystemExit(77)
    script = 'exec setarch "$(uname -m)" -R "$0" threads'
    print(run('tsan threads', ['env', 'TSAN_OPTIONS=halt_on_error=1', 'sh', '-c', script, tsan]), end='')
    print('PASS TSan: no data race between the loader, the frame thread and the worker')
else:
    arm = build('long-grid-arm', 'arm-linux-gnueabi-gcc', ['-march=armv7-a'])
    for part in ([], ['threads']):
        print(run('arm', ['qemu-arm', '-L', '/usr/arm-linux-gnueabi', arm, *part]), end='')
