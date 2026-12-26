"""The stock event hook's 1 ms rest (xz_stock_breath) is not taken while stock publishes CLASSIC frames.

  python verify_stock_breath.py [--zig ZIG]
Extracts xz_stock_breath() and its constants from vendor/tools/xz_runtime/xz_directfb_hook.c and runs
test_stock_breath.c over a model clock with ASan/UBSan (gcc, or zig cc without the address sanitizer's runtime when
--zig is given). Also checks that every CLASSIC flip stamps the time the rest reads."""
from pathlib import Path
import argparse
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


start = source.index('#ifndef XZ_STOCK_BREATH_FLIP_MS')
breath = source[start:source.index('void xz_stock_breath(void) {', start)] + extract('void xz_stock_breath(void) {')
# The stamp is taken on entry to the CLASSIC flip, before a flip can be dropped or return early; a flip held back for
# MODERN or MODS never reaches it.
flip = extract('static DFBResult classic_primary_flip(')
stamp = 'stock_flipped_ms = now ? now : 1u;'
assert stamp in flip and flip.index(stamp) < flip.index('return DFB_OK;') and source.count(stamp) == 1
hooked = extract('static DFBResult hooked_primary_flip(')
assert hooked.index('classic_primary_flip(thiz, region, flags);') < hooked.index('stock_frame_pace();')

with tempfile.TemporaryDirectory(prefix='xz-stock-breath-') as folder:
    (Path(folder) / 'stock_breath_source.inc').write_text(breath)
    binary = Path(folder) / 'breath.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                    '-Werror', '-I', folder, str(here / 'test_stock_breath.c'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
