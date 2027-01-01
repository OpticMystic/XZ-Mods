#!/usr/bin/env python3
"""The stem mix for a deck that asks for it a frame at a time: the same samples as the full pass, and cheap enough.

    python3 mods/audio/tests/verify_short_blocks.py [--cc gcc] [--arm-cc arm-linux-gnueabi-gcc] [--calls 300000]

With MASTER TEMPO off the stock player calls 55,000 times a second and deck. At 2,100 to 2,700 ARM instructions a call two
decks with a stem muted took half of core 3, and the audio thread was late. Counted under qemu-arm, when it is there.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from verify_raw4 import FLAGS, SOURCES, SUPPRESSED, run  # noqa: E402

AUDIO, RAM = HERE.parent, HERE.parents[1] / 'ram'
HOOK = [AUDIO / name for name in ('native_reader.c', 'stem_cache.c', 'stem_mix.c', 'stem_wave.c', 'trace.c')] + \
       [RAM / name for name in ('cache.c', 'runtime.c', 'removal.c', 'presentation.c', 'pin.c', 'budget.c')]
HOOK_MOST = 780  # the mix and all that decks 1 and 2 do around it; 3,212 before
LOADED_MOST = 780  # the same for a deck just loaded that stands, asked for 64 times a block like one that plays; 2,736 before
MOST = {'steady': 420, 'held': 340, 'muted': 340, 'unity': 240, 'waits': 340, 'fresh': 340, 'check': 340, 'lining': 440}  # ARM instructions a call of one frame


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--arm-cc', default='arm-linux-gnueabi-gcc')
    parser.add_argument('--calls', type=int, default=300000)
    args = parser.parse_args()
    # The test includes overcue_stream.c to look into the stream.
    sources = [HERE / 'test_short_blocks.c' if path.name == 'test_raw4.c' else path for path in SOURCES if path.name != 'overcue_stream.c']
    with tempfile.TemporaryDirectory(prefix='xz-short-') as name, concurrent.futures.ThreadPoolExecutor(6) as pool:
        root = Path(name)
        (root / 'suppressed').write_text(SUPPRESSED)
        environment = {**os.environ, 'TSAN_OPTIONS': f'suppressions={root}/suppressed'}
        arm = shutil.which(args.arm_cc) and shutil.which('qemu-arm')
        builds = {'address': [*shlex.split(args.cc), '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'],
                  'thread': [*shlex.split(args.cc), '-O1', '-fsanitize=thread'], 'plain': [*shlex.split(args.cc), '-O2']}
        if arm:
            builds['arm'] = [args.arm_cc, '-static', '-O2', '-mcpu=cortex-a9', '-marm', '-mfloat-abi=softfp', '-mfpu=neon']
        hook = [*sources, HERE / 'test_short_hook.c', *HOOK]
        making = [pool.submit(run, [*flags, *FLAGS, *sources, '-pthread', '-lm', '-o', root / kind]) for kind, flags in builds.items()]
        making += [pool.submit(run, [*flags, *FLAGS, '-DSHORT_HOOK', *hook, '-pthread', '-lm', '-o', root / f'{kind}-hook'])
                   for kind, flags in builds.items() if kind != 'thread']
        for made in making:
            made.result()
        jobs = [pool.submit(run, [root / kind, 'run', seed, args.calls // (3 if kind == 'address' else 1)])
                for kind, seed in (('address', 1), ('address', 2), ('plain', 3), ('plain', 4), ('plain', 5))]
        jobs.append(pool.submit(run, ['setarch', os.uname().machine, '-R', root / 'thread', 'race', 12], env=environment))
        jobs += [pool.submit(run, [root / f'{kind}-hook', 'run', seed, args.calls // (3 if kind == 'address' else 1)])
                 for kind, seed in (('address', 1), ('address', 2), ('plain', 3), ('plain', 4), ('plain', 5), ('plain', 6))]
        for job in jobs:
            print(job.result().decode(), end='')
        if not arm:
            print('SKIPPED: the ARM count needs qemu-arm and', args.arm_cc)
            return

        def count(state, calls):
            program = f'{root}/arm-hook {state} {calls}' if state in ('cost', 'loaded') else f'{root}/arm cost {state} {calls}'
            trace = f'qemu-arm -cpu cortex-a9 -singlestep -d exec,nochain -D /dev/stdout {program} | grep -c ^Trace'
            return int(subprocess.run(trace, shell=True, capture_output=True, check=True).stdout)
        most = {**MOST, 'cost': HOOK_MOST, 'loaded': LOADED_MOST}
        costs = {state: (pool.submit(count, state, 1500), pool.submit(count, state, 500)) for state in most}
        costs = {state: (more.result() - less.result()) // 1000 for state, (more, less) in costs.items()}
        print('  ARM instructions a call of one frame:', ', '.join(f'{state} {cost}' for state, cost in costs.items()))
        assert all(cost < most[state] for state, cost in costs.items())
        print('PASS cheap enough for the audio thread')


if __name__ == '__main__':
    main()
