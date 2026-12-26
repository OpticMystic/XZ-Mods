#!/usr/bin/env python3
"""Guard the player's memory against large thread-local arrays in the runtime.

The runtime is LD_PRELOADed: every thread the player creates pays for all of its thread-local storage, whether or not
it draws (mods/xz_draw_slots.h). This compiles each runtime source that names thread-local storage and fails when one
holds more than FILE_BUDGET bytes, then runs test_draw_slots.c and test_layered_threads.c (plain, with test_draw_slots.c
counting every allocation; ASan + UBSan; TSan). With --library it also checks a built libxz-mods .so.

Usage: python verify_thread_storage.py [--library libxz-mods-development.so] [--list]
"""
import argparse
import concurrent.futures
import pathlib
import re
import shutil
import subprocess
import tempfile

MODS = pathlib.Path(__file__).resolve().parents[1]
FILE_BUDGET = 2048
LIBRARY_BUDGET = 8192
THREAD_LOCAL = re.compile(r'\b(_Thread_local|__thread|thread_local|XZ_DRAW_SLOT_POOL)\b')
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
# As tests/verify_rt_locks.py: not linked into the player.
SKIP = re.compile(r'(^|/)(tests?|vendor|gzdoom|doom|kart|support|integration|sdk/examples)/|(^|/)(test|preview|bench|nav|probe|export)_[^/]*$|'
                  r'(^|/)preview\.c$|_test\.c$')


def names_thread_local(path, seen):
    """The source, or a header it includes from this tree, declares thread-local storage."""
    path = path.resolve()
    if path in seen or not path.is_file():
        return False
    seen.add(path)
    text = path.read_text(encoding='utf-8', errors='replace')
    return bool(THREAD_LOCAL.search(text)) or any(
        names_thread_local(path.parent / name, seen) for name in INCLUDE.findall(text) if name != 'xz_draw_slots.h')


ARM = shutil.which('arm-linux-gnueabi-gcc')


def section_bytes(path, folder):
    """Bytes of .tbss and .tdata; None for a source that builds for the player only, when there is no ARM compiler."""
    target = pathlib.Path(folder) / (path.relative_to(MODS).as_posix().replace('/', '_') + '.o')
    compiler = [ARM, '-mcpu=cortex-a9', '-mfloat-abi=softfp', '-mfpu=neon'] if ARM else ['gcc']
    done = subprocess.run([*compiler, '-O0', '-w', '-std=gnu11', '-c', str(path), '-o', str(target)], capture_output=True, text=True)
    if done.returncode:
        if not ARM and 'ARM' in done.stderr:
            return None
        raise SystemExit(done.stderr)
    headers = subprocess.run(['readelf', '-SW', str(target)], check=True, capture_output=True, text=True).stdout
    return sum(int(size, 16) for size in re.findall(r'\] \.t(?:bss|data)\S*\s+\S+\s+\S+\s+\S+\s+([0-9a-f]+)', headers))


TESTS = {'test_draw_slots': ['ui/wave_viewport.c'], 'test_layered_threads': ['ui/layered_wave.c']}
BUILDS = {'plain': ['-DXZ_COUNT_ALLOCATIONS'],
          'asan-ubsan': ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'],
          'tsan': ['-fsanitize=thread']}


def run_test(folder, test, name):
    binary = pathlib.Path(folder) / f'{test}-{name}'
    subprocess.run(['gcc', '-O1', '-g', '-std=c11', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
                    *BUILDS[name], str(MODS / 'tests' / (test + '.c')), *(str(MODS / f) for f in TESTS[test]), '-pthread',
                    '-lm', '-o', str(binary)], check=True)
    # TSan needs a fixed address layout; a container that forbids that cannot run it.
    fixed = name == 'tsan' and subprocess.run(['setarch', '-R', 'true'], capture_output=True).returncode == 0
    done = subprocess.run([*(['setarch', '-R'] if fixed else []), str(binary)], capture_output=True, text=True, timeout=300)
    if name == 'tsan' and done.returncode and re.search(r'personality|unexpected memory mapping', done.stderr):
        return f'{test} {name}', 0, 'NOTE not run: this host does not let ThreadSanitizer fix its address layout\n'
    return f'{test} {name}', done.returncode, done.stdout + done.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--library', type=pathlib.Path, help='also check this built ARM runtime')
    parser.add_argument('--list', action='store_true', help='print every source and its bytes')
    args = parser.parse_args()
    sources = [p for p in sorted(MODS.rglob('*.c')) if not SKIP.search(p.relative_to(MODS).as_posix())]
    sources = [p for p in sources if names_thread_local(p, set())]
    names = {p.relative_to(MODS).as_posix() for p in sources}
    if not {'ui_runtime.c', 'ui/native_wave.c', 'ui/native_wave_runtime.c', 'ui/layered_wave_runtime.c'} <= names:
        raise SystemExit('FAIL the scan no longer finds the drawing sources: ' + ', '.join(sorted(names)))
    failed = False
    with tempfile.TemporaryDirectory(prefix='xz-thread-storage-') as folder, concurrent.futures.ThreadPoolExecutor(4) as pool:
        tests = [pool.submit(run_test, folder, test, name) for test in TESTS for name in BUILDS]
        sizes = dict(zip(sources, pool.map(lambda p: section_bytes(p, folder), sources)))
        for path in [p for p, size in sizes.items() if size is None]:
            print(f'NOTE {path.relative_to(MODS).as_posix()} builds for ARM only: not measured without arm-linux-gnueabi-gcc')
            del sizes[path]
        for path, size in sorted(sizes.items(), key=lambda item: -item[1]):
            if size > FILE_BUDGET:
                failed = True
                print(f'FAIL {path.relative_to(MODS).as_posix()}: {size} bytes of thread-local storage in every player '
                      f'thread (limit {FILE_BUDGET}); use XZ_DRAW_SLOT_POOL (xz_draw_slots.h)')
            elif args.list:
                print(f'{size:7d}  {path.relative_to(MODS).as_posix()}')
        for test in tests:
            name, code, output = test.result()
            print(f'--- {name}\n{output}', end='')
            if code:
                failed = True
                print(f'FAIL {name}: exit {code}')
    if args.library:
        headers = subprocess.run(['readelf', '-lW', str(args.library)], check=True, capture_output=True, text=True).stdout
        size = int(re.search(r'^\s*TLS\s+(?:0x\S+\s+){4}(0x[0-9a-f]+)', headers, re.M).group(1), 16)
        failed |= size > LIBRARY_BUDGET
        print(f'{"FAIL" if size > LIBRARY_BUDGET else "PASS"} {args.library.name}: {size} bytes of thread-local storage (limit {LIBRARY_BUDGET})')
    if failed:
        raise SystemExit(1)
    print(f'PASS {len(sizes)} runtime sources, {sum(sizes.values())} bytes of thread-local storage in all, none above {FILE_BUDGET}')


if __name__ == '__main__':
    main()
