"""Verify pixel-level 4-deck and 2-deck Classic waveform beat-tick alignment across mixed pitch offsets,
stock stat-lag phase projection, and 2x/half-time tracks under ASan/UBSan and TSan (or zig cc UBSan)."""
import argparse
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()

root = Path(__file__).resolve().parent
sources = [
    'test_classic_wave_align.c',
    'layered_wave_runtime.c',
    'native_wave.c',
    'wave_viewport.c',
    'extra_lane.c',
    'extra_detail.c',
    'layered_wave.c',
    'ui_draw.c',
    'route_card.c',
    'cable_anim.c',
    'deck_view.c',
]
common = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation']

with tempfile.TemporaryDirectory(prefix='xz-classic-align-') as folder:
    if args.zig:
        runs = [('zig-ubsan', [args.zig, 'cc', '-fsanitize=undefined', '-fno-sanitize-recover=all', *common])]
    else:
        runs = [
            ('gcc-asan-ubsan', ['gcc', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', *common]),
            ('gcc-tsan', ['gcc', '-fsanitize=thread', '-fno-sanitize-recover=all', '-Wno-format-truncation', *common]),
        ]
    for label, compiler in runs:
        binary = Path(folder) / f'classic-align-{label}'
        subprocess.run([*compiler, *[str(root / f) for f in sources], '-pthread', '-lm', '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
