"""The statistics line's CLASSIC cost fields: the real stats writer over a model clock and report queue.

  python verify_classic_gui_cost.py [--zig ZIG]
Extracts classic_paint_cost(), classic_cost_window() and write_runtime_stats_if_due() from
vendor/tools/xz_runtime/xz_directfb_hook.c and runs test_classic_gui_cost.c with ASan/UBSan (gcc, or zig cc without the
address sanitizer's runtime when --zig is given). Also checks that the mods export the counters the line reads."""
from pathlib import Path
import argparse
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
runtime = here.parents[1] / 'vendor/tools/xz_runtime'
source = (runtime / 'xz_directfb_hook.c').read_text()


def extract(signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


# The receiver reads the counters by these names and layouts, and the mods define them so.
ui_runtime = (here.parent / 'ui_runtime.c').read_text()
wave_runtime = (here.parent / 'ui/native_wave_runtime.c').read_text()
assert 'dlsym(RTLD_DEFAULT, "xz_mods_classic_cost_v1")' in source
assert 'dlsym(RTLD_DEFAULT, "xz_native_wave_cost_v1")' in source
assert re.search(r'visibility\("default"\),used\)\) uint32_t xz_mods_classic_cost_v1\[XZ_CLASSIC_COST_WORDS\]=\{1,XZ_CLASSIC_COST_WORDS\};', ui_runtime)
assert re.search(r'enum \{ XZ_CLASSIC_COST_WORKER=2,XZ_CLASSIC_COST_WORKER_US,XZ_CLASSIC_COST_FRAME,XZ_CLASSIC_COST_FRAME_US,\s*XZ_CLASSIC_COST_SERVED,XZ_CLASSIC_COST_MASTER,XZ_CLASSIC_COST_REPAINT,XZ_CLASSIC_COST_HELD,\s*XZ_CLASSIC_COST_SKIPPED,XZ_CLASSIC_COST_WORDS \};', ui_runtime)
# Words 7 and 8 are read only from a runtime that has them; the redraw is counted where stock is asked for it.
assert 'mods_master_cost = mods_classic_cost && mods_classic_cost[1] >= 9u ? mods_classic_cost : NULL;' in source
assert 'mods_hold_cost = mods_classic_cost && mods_classic_cost[1] >= 11u ? mods_classic_cost : NULL;' in source
skin_runtime = (here.parent / 'ui/native_skin_runtime.c').read_text()
repaint = skin_runtime[skin_runtime.index('static void native_repaint(void){'):]
assert repaint.index('xz_ui_runtime_stock_repainted();') < repaint.index('(uintptr_t)0x1852c4)(NULL);')
assert re.search(r'visibility\("default"\)\)\) uint32_t xz_native_wave_cost_v1\[5\]=\{1\};', wave_runtime)
# The band's pictures, stock's own waveform columns and the waveform surface's time.
band_runtime = (here.parent / 'ui/classic_mixer_runtime.c').read_text()
layered_runtime = (here.parent / 'ui/layered_wave_runtime.c').read_text()
for name in ('xz_classic_band_cost_v1', 'xz_layered_stock_columns_v1', 'xz_layered_wave_proof_v1'):
    assert 'dlsym(RTLD_DEFAULT, "%s")' % name in source, name
assert re.search(r'visibility\("default"\),used\)\) uint32_t xz_classic_band_cost_v1\[4\]=\{1\};', band_runtime)
assert re.search(r'visibility\("default"\),used\)\) uint32_t xz_layered_stock_columns_v1;', layered_runtime)
assert re.search(r'visibility\("default"\)\)\) uint32_t xz_layered_wave_proof_v1\[12\]=\{2\};', layered_runtime)
# The paint is timed around the mods' work only: stock's own flip of its region stays outside.
flip = extract('static DFBResult classic_primary_flip(')
assert flip.index('uint64_t paint_began = monotonic_us();') < flip.index('capture_mods_native(thiz);')
assert flip.index('classic_paint_cost(paint_began, monotonic_us());') < flip.index('result = original_primary_flip(thiz, region, flags);')
# Stock's own flip is timed on its own, after the paint and before the mods' patches.
assert (flip.index('classic_paint_cost(paint_began, monotonic_us());') < flip.index('uint64_t flip_began = monotonic_us();')
        < flip.index('result = original_primary_flip(thiz, region, flags);') < flip.index('classic_flip_cost(flip_began, monotonic_us());')
        < flip.index('uint64_t patches_began'))

# The stats line is built in a buffer as large as a queued report's text.
reports = (runtime / 'xz_display_reports.h').read_text()
text = int(re.search(r'struct xz_display_report \{ unsigned kind; size_t length; char text\[(\d+)\]; \};', reports).group(1))
assert re.search(r'char line\[%d\];' % text, extract('static void write_runtime_stats_if_due('))

with tempfile.TemporaryDirectory(prefix='xz-classic-cost-') as folder:
    (Path(folder) / 'classic_cost_source.inc').write_text(
        extract('static void classic_paint_cost(') + extract('static void classic_flip_cost(') + extract('static uint32_t classic_cost_window(') +
        extract('static void write_runtime_stats_if_due('))
    binary = Path(folder) / 'cost.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-D_DEFAULT_SOURCE', '-O2', '-g', '-UNDEBUG',
                    '-Wall', '-Wextra', '-Werror', '-Wno-unused-result', '-DREPORT_TEXT=%d' % text, '-I', str(runtime), '-I', folder, str(here / 'test_classic_gui_cost.c'), '-o', str(binary)],
                   check=True)
    subprocess.run([str(binary)], check=True)
