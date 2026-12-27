"""How fast a deck gets its prepared stems, and what they may wait for (test_stem_load.c). Linux host, ffmpeg.

    python3 verify_stem_load.py [--cc gcc] [--sanitizer address|thread]      (--cc 'zig cc' where gcc's TSan cannot start)
    python3 verify_stem_load.py --bench <stick from stem_load_fixture.py> [--mods <mods folder>] [--before] [--seconds 60]

--bench runs the timing model (bench_stem_load.c); --mods builds another checkout's engine with this harness, --before
says that checkout predates this test."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
CASES = ['copies', 'other-deck', 'moved-on', 'wrong-file', 'stop', 'catalog', 'extra', 'second-playing', 'second-cued']
AUDIO = ['native_reader.c', 'stem_cache.c', 'stem_mix.c', 'stem_decode.c', 'overcue_file.c', 'overcue_stream.c', 'stem_pool.c',
         'foreign_stems.c', 'stem_media.c', 'stem_mp3.c', 'stem_wave.c', 'trace.c', 'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']
RAM = ['cache.c', 'runtime.c', 'removal.c', 'presentation.c', 'pin.c', 'budget.c']
CALLS = ('fread', 'pread', 'pread64', 'posix_fadvise', 'posix_fadvise64')
WRAP = ['-Wl,' + ','.join('--wrap=' + name for name in (*CALLS, 'drflac_open_memory'))]
MACRO_WRAP = ['-DXZ_HOST_MACRO_WRAP', *(f'-D{name}=__wrap_{name}' for name in CALLS)]  # zig's linker has no --wrap
# As tests/verify_extra_stems.py; xz_oc_stream_diag copies plain diagnostic counters (overcue_stream.c says so).
SUPPRESSED = 'race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n'


def build(cc, mods, main, binary, flags):
    # runtime.c is included by stem_load_host.h: its folder comes from -iquote, so --mods can name another checkout.
    text = (HERE / 'stem_load_host.h').read_text()
    folder = binary.parent / (binary.name + '-host')
    folder.mkdir()
    (folder / 'stem_load_host.h').write_text(text.replace('#include "../', f'#include "{mods}/audio/').replace(f'{mods}/audio/../', f'{mods}/'))
    (folder / main).write_text((HERE / main).read_text().replace('#include "../../', f'#include "{mods}/'))
    subprocess.run([*shlex.split(cc), '-std=gnu11', '-U_FORTIFY_SOURCE', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
                    '-Wno-unused-function', '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', *flags, str(folder / main),
                    *(str(mods / 'audio' / name) for name in AUDIO), *(str(mods / 'ram' / name) for name in RAM), str(mods / 'extra_stems.c'),
                    *(MACRO_WRAP if 'zig' in cc else WRAP), '-pthread', '-lm', '-o', str(binary)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default='gcc')
    parser.add_argument('--sanitizer', choices=['address', 'thread'])
    parser.add_argument('--bench', type=Path)
    parser.add_argument('--mods', type=Path, default=HERE.parents[1])
    parser.add_argument('--before', action='store_true')
    parser.add_argument('--seconds', type=int, default=60)
    parser.add_argument('--only', choices=CASES)
    args = parser.parse_args()
    before = ['-DXZ_STEM_LOAD_BEFORE', '-DXZ_LOAD_BEGIN=xz_ram_track_load_begin'] if args.before else []
    with tempfile.TemporaryDirectory(prefix='xz-stem-load-') as folder:
        folder = Path(folder)
        if args.bench:
            build(args.cc, args.mods.resolve(), 'bench_stem_load.c', folder / 'bench', ['-O2', *before])
            sys.exit(subprocess.run([str(folder / 'bench'), str(args.bench), str(args.seconds)], timeout=args.seconds + 30).returncode)
        flags = {'address': ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'], 'thread': ['-O1', '-fsanitize=thread'],
                 None: ['-O2']}[args.sanitizer]
        cases = [args.only] if args.only else CASES
        with ThreadPoolExecutor(8) as pool:
            made = pool.submit(subprocess.run, [sys.executable, str(HERE / 'stem_load_fixture.py'), str(folder / 'stick'), '20', '300'], check=True)
            build(args.cc, args.mods.resolve(), 'test_stem_load.c', folder / 'test', flags)
            made.result()
            (folder / 'suppressed').write_text(SUPPRESSED)
            environment = dict(os.environ, TSAN_OPTIONS=f"suppressions={folder / 'suppressed'}")

            def one(case):
                stick = folder / ('stick-' + case)
                shutil.copytree(folder / 'stick', stick)
                return case, subprocess.run([str(folder / 'test'), case, str(stick)], capture_output=True, text=True, timeout=240, env=environment)
            results = list(pool.map(one, cases))
    for case, ran in results:
        print(ran.stdout.strip() if not ran.returncode else f'FAIL {case}: exit {ran.returncode}\n{ran.stdout}{ran.stderr}')
    sys.exit(any(ran.returncode for _, ran in results))


if __name__ == '__main__':
    main()
