#!/usr/bin/env python3
"""The SHA-256 every stem page and source file is checked with (audio/vendor/sha256): right for every length and split, and
cheap enough on the player's processor.

    python3 mods/audio/tests/verify_sha256.py [--cc gcc] [--arm-cc arm-linux-gnueabi-gcc]

Three quarters of a stem worker's time went into the plain version: 58 ARM instructions a byte. Decks that jumped soon after
a load waited 10 s and more for their stems. Counted under qemu-arm, when it and the ARM compiler are there.
"""
import argparse
import hashlib
import os
from pathlib import Path
import random
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SOURCES = [HERE / 'test_sha256.c', HERE.parent / 'vendor/sha256/sha256.c']
MOST = 36  # ARM instructions a byte


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--arm-cc', default='arm-linux-gnueabi-gcc')
    args = parser.parse_args()
    dice = random.Random(1)
    with tempfile.TemporaryDirectory(prefix='xz-sha256-') as name:
        host, arm = Path(name) / 'host', Path(name) / 'arm'
        subprocess.run([args.cc, '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        *SOURCES, '-o', host], check=True)
        cases = [(length, ()) for length in (*range(0, 131), 65535, 65536, 65537, 300001)]
        cases += [(dice.randrange(70000), tuple(dice.choice((1, 3, 55, 56, 63, 64, 65, 127, 128, 129, 4096, 32768)) for _ in range(dice.randrange(1, 5))))
                  for _ in range(150)]
        for length, pieces in cases:
            data = dice.randbytes(length)
            got = subprocess.run([host, *map(str, pieces)], input=data, capture_output=True, check=True).stdout.decode().strip()
            assert got == hashlib.sha256(data).hexdigest(), (length, pieces)
        print(f'PASS {len(cases)} lengths and splits')
        if not shutil.which(args.arm_cc) or not shutil.which('qemu-arm'):
            print('SKIPPED: the ARM count needs qemu-arm and', args.arm_cc)
            return
        subprocess.run([args.arm_cc, '-static', '-std=c11', '-O2', '-mcpu=cortex-a9', '-marm', '-mfloat-abi=softfp', '-mfpu=neon', *SOURCES, '-o', arm], check=True)

        def count(blocks):
            trace = f'qemu-arm -cpu cortex-a9 -singlestep -d exec,nochain -D /dev/stdout {arm} speed {blocks} | grep -c ^Trace'
            return int(subprocess.run(trace, shell=True, capture_output=True, check=True).stdout)
        cost = (count(9) - count(1)) / 65536
        print(f'  {cost:.1f} ARM instructions a byte')
        assert cost < MOST
        print('PASS cheap enough for the player')


if __name__ == '__main__':
    main()
