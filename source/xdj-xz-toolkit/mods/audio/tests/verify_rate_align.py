#!/usr/bin/env python3
"""Worker alignment across rates: host sanitizers, optional ARM parity and instruction counts.

  python3 verify_rate_align.py --out OUT [--arm] [--before SOURCE]

--before supplies the original overcue_stream.c for an actual before/after cost measurement.
Without it, the red build removes only the common-band comparison. No git revision is pinned.
Fixtures need NumPy and SciPy, like the desktop resampler. All outputs stay below OUT; no device access.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import wave

HERE = Path(__file__).resolve().parent
AUDIO, MODS = HERE.parent, HERE.parents[1]
SOURCES = ['tests/test_rate_align.c', 'overcue_file.c', 'stem_decode.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c',
           'stem_mp3.c', 'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']
FLAGS = ['-std=c11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
         '-ffunction-sections', '-fdata-sections']


def run(cmd, check=True):
    p = subprocess.run(list(map(str, cmd)), capture_output=True, text=True)
    if check and p.returncode:
        raise RuntimeError(' '.join(map(str, cmd)) + '\n' + p.stdout + p.stderr)
    return p


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('--arm', action='store_true')
    p.add_argument('--before', type=Path)
    args = p.parse_args()
    out = args.out.resolve(); out.mkdir(parents=True, exist_ok=False)
    cases = out / 'cases'
    run([sys.executable, HERE / 'rate_align_fixture.py', '--out', cases])
    # The original source needs the same relative headers. Symlinks are read-only inputs.
    tree = out / 'before'; tree.mkdir(); (tree / 'audio').mkdir()
    for entry in MODS.iterdir():
        if entry.name != 'audio': (tree / entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
    for entry in AUDIO.iterdir():
        if entry.name != 'overcue_stream.c': (tree / 'audio' / entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
    original = (args.before or AUDIO / 'overcue_stream.c').read_bytes().decode()
    if not args.before:
        old = 'int got=align_common_band(capture,reference,frames,s->rate,reach,&offset,&scale,&score);'
        assert original.count(old) == 1
        original = original.replace(old, 'int got=align_correlate_within(capture,reference,frames,reach,&offset,&scale,&score);')
    before = tree / 'audio/overcue_stream.c'; before.write_bytes(original.encode())
    outputs, receipt = {}, {'checks': {}, 'instructions': {}}
    for arch in ('host', 'arm') if args.arm else ('host',):
        for version in ('before', 'after'):
            binary = out / f'{arch}-{version}'
            extra = ['-DXZ_STREAM_SOURCE="' + str(before) + '"'] if version == 'before' else []
            extra += ['-static', '-mcpu=cortex-a9', '-marm', '-mfloat-abi=softfp', '-mfpu=neon'] if arch == 'arm' else \
                     ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
            run(['arm-linux-gnueabi-gcc' if arch == 'arm' else 'gcc', *FLAGS, *extra,
                 *(AUDIO / f for f in SOURCES), '-Wl,--gc-sections', '-pthread', '-lm', '-o', binary])
            if arch == 'arm' and version == 'before': continue
            failed, rows = [], {}
            with (out / f'{arch}-{version}.log').open('w') as log:
                for case in sorted(cases.glob('*.bin')):
                    r = run([*(['qemu-arm', '-cpu', 'cortex-a9'] if arch == 'arm' else []), binary, case], check=False)
                    rows[case.name] = r.stdout; log.write(r.stdout + r.stderr)
                    if r.returncode: failed.append(case.name)
            outputs[arch, version] = rows
            receipt['checks'][f'{arch}-{version}'] = {'cases': len(rows), 'failed': failed}
            print(arch, version, len(failed), 'failures of', len(rows), flush=True)
            if version == 'after': assert not failed, failed
            else: assert any('-noise-' in f and not f.startswith('44100-') for f in failed), 'the red build missed R3'
    # Exact equal-rate output comparison with the actual baseline, not just rounded offsets.
    for name, line in outputs['host', 'before'].items():
        if name.startswith('44100-'): assert line == outputs['host', 'after'][name], name
    source = out / 'native-48.wav'
    with wave.open(str(source), 'wb') as w:
        w.setparams((2, 2, 48000, 0, 'NONE', '')); w.writeframes(bytes(48000 * 4))
    print(run([out / 'host-after', 'native', source]).stdout, end='')
    if args.arm:
        plugin = out / 'count.so'
        run(['gcc', '-shared', '-fPIC', '-O2', HERE / 'count_arm_instructions.c', '-o', plugin])
        for rate in (44100, 48000, 96000):
            for shift in ('0', '5021' if rate == 44100 else '5021.2'):
                costs = {}
                for version in ('before', 'after'):
                    counts = []
                    for calls in (1, 2):
                        r = run(['qemu-arm', '-cpu', 'cortex-a9', '-plugin', plugin, out / f'arm-{version}',
                                 cases / f'{rate}-noise-{shift}-1.bin', calls])
                        counts.append(int(re.search(r'ARM_INSTRUCTIONS=(\d+)', r.stderr)[1]))
                    costs[version] = counts[1] - counts[0]
                if args.before and rate == 44100:
                    assert costs['after'] <= costs['before'], ('equal-rate cost regressed', costs)
                receipt['instructions'][f'{rate}/{shift}'] = costs
                print('ARM instructions/estimate', rate, shift, costs, flush=True)
    (out / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print('PASS rate alignment; original threshold, wrong-track and ambiguity checks; equal-rate results unchanged')


if __name__ == '__main__':
    main()
