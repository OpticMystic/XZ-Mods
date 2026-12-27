"""CLASSIC runs at stock's own rate: the real flip hook over a two-buffer panel model with a 61.6 Hz blank.

  python verify_classic_flip.py [--zig ZIG]
Extracts hooked_primary_flip() and classic_primary_flip() from vendor/tools/xz_runtime/xz_directfb_hook.c and runs
test_classic_flip.c with ASan/UBSan (gcc, or zig cc without the address sanitizer's runtime when --zig is given)."""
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


consumer = (runtime / 'xz_display_pipeline_consumer.h').read_text()
# Every writer of the scan-out tells the CLASSIC path that the panel no longer shows stock's flips.
for text, pattern in (
    (source, r'xz_frame_copy_present\((?:mapping|scanout), fix\.line_length, prepared\);'),
    (consumer, r'xz_frame_copy_present\(mapping,pitch,slot->pixels\);'),
    (extract('static void *primary_60hz_presenter('), r'1600u\);\s*\}'),
):
    m = re.search(pattern, text)
    assert m, pattern
    assert text[m.end():].lstrip().startswith('__atomic_store_n(&classic_front_stale'), pattern

with tempfile.TemporaryDirectory(prefix='xz-classic-flip-') as folder:
    (Path(folder) / 'classic_flip_source.inc').write_text(
        extract('static void classic_compose_end(') + extract('static DFBResult classic_primary_flip(') + extract('static DFBResult hooked_primary_flip('))
    binary = Path(folder) / 'flip.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    (Path(folder) / 'classic_blit_source.inc').write_text(extract('static DFBResult hooked_primary_blit('))
    for test in ('test_classic_flip.c', 'test_classic_compose.c'):
        subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=gnu11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                        '-Werror', '-I', str(runtime), '-I', folder, str(here / test), '-pthread', '-o', str(binary)],
                       check=True)
        subprocess.run([str(binary)], check=True)
