"""TRACK SEARCH held + jog on DECK 1/2 after a MODERN load (STOCK-PARITY D6), on host, ASan/UBSan, TSan and ARM, and one mutant
per part of the fix, each of which must fail.

Usage: python mods/tests/verify_track_search.py --out FOLDER
test_track_search_shell.c runs the real shell runtime against stock's key machine and load refusals. Needs gcc,
arm-linux-gnueabi-gcc and qemu-arm (WSL Ubuntu on Windows). Nothing touches a device.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--tsan-no-aslr', action='store_true', help='setarch -R for the TSan run, for hosts whose ASLR collides with its mapping')
parser.add_argument('--only', default='', help='run the jobs whose name (host, asan, mutant-release, ...) contains this')
args = parser.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(root / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402

OTHER = ['shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'shell_mysettings.c',
         'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
         'ui/layered_wave_source.c', 'ui/layered_wave.c', *('shell/' + str(path) for path in SHELL_SOURCES)]
SANITIZE = {'host': [], 'arm': ['-mcpu=cortex-a9', '-mfpu=vfpv3', '-mfloat-abi=softfp'],
            'asan': ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie'],
            'tsan': ['-fsanitize=thread', '-fno-pie', '-no-pie']}
# Each is the code as it was before the fix (or without that part of it).
MUTANTS = {
    'release': ('shell_runtime_core.c', 'if(!d->swallowed)d->swallowed=o.release=1;', ''),
    'wait': ('shell_runtime.c', '&&ts_stock_busy(d))continue;', '&&0)continue;'),
    'hold': ('shell_runtime.c', 'if(ts_deck[d].held)__atomic_or_fetch', 'if(ts_deck[d].held&&l.known)__atomic_or_fetch'),
    'turn': ('shell_runtime.c', ' }else if(op==1)', ' }\n if(code==0x4305&&o.swallow){}\n else if(op==1)'),
    'passed': ('shell_runtime.c', 'on.id==ts_post[d].posted_id){', '0){'),
    'playing': ('shell_runtime.c', 'ts_deck_playing(d)||(!settled(&on)&&ts_playing[d]);', '(model.deck[d].known&K(PLAYING))&&model.deck[d].playing;'),
    'refused': ('shell_runtime.c', '&&ts_list[d].from_row!=TS_NO_ROW;', '&&0;'),
    'load_lock': ('shell_runtime.c', 'c.value|=XZ_SHRT_LOAD_TS;', ''),
    'platter': ('shell_runtime.c', 'if(code==0x4306){', 'if(0&&code==0x4306){'),
    'keep_shown': ('shell_runtime.c', '!(ls->built==ls->wanted||ls->keep_shown)', 'ls->built!=ls->wanted'),
    'settle_spin': ('shell_runtime_core.c', 'if(delta&&d->pending)d->at=now;', ''),
    'panel_sent': ('shell_runtime.c', '(back||state||queued||sent||run);', '(back||state||run);'),
    'engine_tail': ('shell_runtime.c', '||deck_engine_loading_locked(d,now))continue;', '||0)continue;'),
    'back_loading': ('shell_runtime.c', 'if(op==0&&ts_deck[d].held&&!o.swallow&&ts_deck_loading_locked(d,now))ts_deck[d].swallowed=o.swallow=1;', ''),
    'player_loadable': ('classic_load.c', 'side[deck].armed = XZ_CL_TS_COMMITTED;', 'side[deck].armed = XZ_CL_TS_IDLE;'),
    'player_unload_40e': ('classic_load.c', 'if(in_dnd_proc && !id_hi && !id_lo) return 1;',
                          'if(0 && in_dnd_proc && !id_hi && !id_lo) return 1;'),
    'commit_preserve': ('classic_load.c', '&& side[deck].armed == XZ_CL_TS_ARMED)', ')'),
}


def linux(path):
    value = str(Path(path).resolve()).replace('\\', '/')
    return '/mnt/' + value[0].lower() + value[2:] if os.name == 'nt' else value


def run(command, check=True):
    prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
    result = subprocess.run(prefix + command, text=True, capture_output=True, timeout=300)
    if check and result.returncode:
        raise RuntimeError(' '.join(command[-3:]) + '\n' + result.stdout + result.stderr)
    return result


def compiler(target):
    return ['arm-linux-gnueabi-gcc' if target == 'arm' else 'gcc', '-std=c11', '-O1', '-g', '-UNDEBUG',
            '-DXZ_CLASSIC_LOAD_PORTABLE_TEST', '-ffunction-sections', '-fdata-sections',
            '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation', '-I' + linux(root), *SANITIZE[target]]


def build(target, name, runtime=None, core=None, classic=None):
    """The test's own object, shell_runtime_core.c and classic_load.c; the rest comes from the target's shared objects."""
    prefix = 'arm-linux-gnueabi-' if target == 'arm' else ''
    obj, core_obj, classic_obj, binary = (linux(args.out / f'{name}{suffix}') for suffix in ('.o', '-core.o', '-classic.o', ''))
    define = [f'-DSHELL_RUNTIME="{linux(runtime)}"', '-Wno-unused'] if runtime else []
    run([*compiler(target), *define, '-c', linux(root / 'tests/test_track_search_shell.c'), '-o', obj])
    run([prefix + 'objcopy', '--remove-section=.init_array', '--remove-section=.fini_array', obj])
    run([*compiler(target), '-c', linux(core or root / 'shell_runtime_core.c'), '-o', core_obj])
    run([*compiler(target), '-c', linux(classic or root / 'classic_load.c'), '-o', classic_obj])
    run([*compiler(target), '-Wl,--gc-sections', obj, core_obj, classic_obj, *(linux(p) for p in shared[target]), '-pthread', '-ldl', '-lm', '-o', binary])
    return binary


def case(job):
    if job in SANITIZE:
        runner = ['qemu-arm', '-L', '/usr/arm-linux-gnueabi'] if job == 'arm' else ['setarch', '-R'] if job == 'tsan' and args.tsan_no_aslr else []
        out = run([*runner, build(job, job)]).stdout.strip()
        if job == 'arm':
            arm_cc = [c for c in compiler('arm') if c != '-DXZ_CLASSIC_LOAD_PORTABLE_TEST']
            arm_bin = linux(args.out / 'classic-load-arm')
            run([*arm_cc, linux(root / 'tests/test_classic_load_arm.c'), linux(root / 'classic_load.c'),
                 linux(root / 'classic_popup.c'), '-pthread', '-o', arm_bin])
            run([*runner, arm_bin, '--partial'])
            out += '\n' + run([*runner, arm_bin]).stdout.strip()
        return f'{job}: ' + out
    name, old, new = MUTANTS[job[len('mutant-'):]]
    text = (root / name).read_text(encoding='utf-8')
    if text.count(old) != 1:
        raise RuntimeError(f'{job}: its text is not in {name} once')
    source = args.out / f'{job}.c'
    source.write_text(text.replace(old, new), encoding='utf-8')
    kind = 'core' if 'core' in name else 'classic' if 'classic' in name else 'runtime'
    result = run([build('host', job, **{kind: source})], check=False)
    if not result.returncode or 'Assertion' not in result.stderr:
        raise RuntimeError(f'{job}: passes without that part of the fix\n{result.stdout}{result.stderr}')
    return f'{job}: fails as it must, {result.stderr.strip().splitlines()[-1].split(": ", 1)[-1][:150]}'


jobs = [job for job in [*SANITIZE, *('mutant-' + name for name in MUTANTS)] if args.only in job]
targets = {job if job in SANITIZE else 'host' for job in jobs}
shared = {t: [args.out / f'{t}-{Path(name).name}.o' for name in OTHER] for t in targets}
with ThreadPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
    list(pool.map(lambda c: run(c), [[*compiler(t), '-c', linux(root / name), '-o', linux(obj)]
                                     for t in targets for name, obj in zip(OTHER, shared[t])]))
    for line in pool.map(case, jobs):
        print(line, flush=True)
print('PASS TRACK SEARCH held + jog on DECK 1/2 after a MODERN load')
