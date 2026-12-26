"""CLASSIC's drawing on the stock interface thread does its per-track and per-column work once, with the same pixels.

  python verify_classic_draw_cost.py [--zig ZIG]
test_layered_overview.c: the 3-BAND/STEMS overview of a published track is drawn without reading its samples again.
test_layered_columns.c: stock's own column drawing is not run under a 3-BAND/STEMS column that covers it.
test_extra_lane_steps.c: a DECK 3/4 lane against the divided form of every column and pixel.
gcc with ASan/UBSan, or zig cc with UBSan when --zig is given. They run side by side."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
lane = (here / 'extra_lane.c').read_text(encoding='utf-8')
loop = lane[lane.index(' for(unsigned x=0;x<WIDTH;x++){\n  struct xz_layered_col *col=&cols[x];'):]
loop = loop[:loop.index(' for(unsigned r=0;r<height;r++){')]
assert loop.count('/span_us') == 1 and 'if(!stepping){' in loop, 'FAIL a lane divides for every column again'
compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']


def run(folder, name, files, extra=()):
    binary = Path(folder) / (name + '.exe')
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=gnu11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                    '-Wno-misleading-indentation', '-Wno-unused-function', '-Wno-unused-variable', *extra,
                    *[str(here / f) for f in files], '-pthread', '-lm', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


with tempfile.TemporaryDirectory(prefix='xz-classic-draw-') as folder, ThreadPoolExecutor(3) as pool:
    jobs = [pool.submit(run, folder, 'overview', ['test_layered_overview.c', 'layered_wave.c'],
                        ['-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']),
            pool.submit(run, folder, 'columns', ['test_layered_columns.c', 'layered_wave.c'],
                        ['-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']),
            pool.submit(run, folder, 'lane', ['test_extra_lane_steps.c', 'wave_viewport.c', 'layered_wave.c', 'ui_draw.c'])]
    for job in jobs:
        job.result()
