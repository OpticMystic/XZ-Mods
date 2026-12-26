"""The vsync waiter and the presenter rest while stock publishes CLASSIC, and take up the blank again for an overlay.

  python verify_display_rest.py [--zig ZIG]
Extracts vsync_waiter(), the rest functions, xz_receiver_next_present_us_v1() and presenter_wait() from
vendor/tools/xz_runtime/xz_directfb_hook.c and runs test_display_rest.c: the real threads over a model of the kernel's
framebuffer lock and a 61.6 Hz blank, in real time (about 5 s). ASan/UBSan with gcc, UBSan with zig cc (--zig).
XZ_TEST_NO_REST=1 builds it with the rest switched off, as before 2026-12-26; the test must then fail."""
from pathlib import Path
import argparse
import os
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


blank = source[source.index('static pthread_mutex_t vsync_mutex'):source.index('/* The presenter and its vsync waiter start on')]
rest = source[source.index('#ifndef XZ_DISPLAY_REST_AFTER_MS'):source.index('static void *vsync_waiter(')]
following = source[source.index('static uint32_t presenter_admitted_sequence;'):source.index('static void presenter_wait(')]
code = (blank + rest + extract('static void *vsync_waiter(') +
        extract('__attribute__((visibility("default"))) uint64_t xz_receiver_next_present_us_v1(') +
        following + extract('static void presenter_wait('))
# The presenter's loop: rest first, then the blank, then the look that may start a rest. The test's loop does the same.
loop = extract('static void *framebuffer_presenter(')
loop = loop[loop.index('for (;;) {'):]
assert loop.index('if (!dp_state && display_resting()) { presented_sequence = 0; continue; }') < loop.index('presenter_wait(&deadline_us);') \
    < loop.index('int overlay_enabled = overlay_is_active();') < loop.index('display_rest_note(overlay_enabled,') < loop.index('if(dp_state){\n            prepared=NULL;')

with tempfile.TemporaryDirectory(prefix='xz-display-rest-') as folder:
    (Path(folder) / 'display_rest_source.inc').write_text(code)
    binary = Path(folder) / 'rest.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    off = ['-DXZ_DISPLAY_REST_AFTER_MS=1000000000u'] if os.environ.get('XZ_TEST_NO_REST') == '1' else []
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                    '-Werror', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-but-set-variable', *off, '-I', folder, '-I', str(runtime), '-I', str(here.parent),
                    str(here / 'test_display_rest.c'), '-pthread', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
