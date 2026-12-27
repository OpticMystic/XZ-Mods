"""MODERN gets its first frame when stock stops drawing before the shell may take the screen (boot in CLASSIC).

  python verify_boot_pump.py [--zig ZIG]
Extracts candidate(), owns_now(), set_owns() and the owner tick's repaint pump from shell_runtime.c and runs
test_boot_pump.c, which drives them with the real paint rules of xz_classic_flip.h over a model of stock at boot.
ASan/UBSan with gcc, or UBSan with zig cc when --zig is given."""
from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
runtime = here.parents[1] / 'vendor/tools/xz_runtime'
source = (here.parent / 'shell_runtime.c').read_text()


def extract(signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


# The pump as the owner tick runs it, whatever it holds: a tree without the first-frame part fails in the test.
tick = extract('void xz_shell_runtime_owner_tick(void) {')
start = tick.index(' /* The receiver pumps the shell while it owns the screen.')
pump = tick[start:tick.index(' roll_second(now);', start)]
assert tick.index('if(pump)xz_native_skin_request_repaint();') > start
# The model's frame below takes the screen as the real one does.
frame = extract('int xz_shell_runtime_frame(')
assert 'if(!enabled||!candidate(in->eligible,in->theme)){set_owns(0);goto done;}' in frame
assert 'if(!owns_now(in->eligible,in->theme)){set_owns(0);goto done;}\n set_owns(1);' in frame

with tempfile.TemporaryDirectory(prefix='xz-boot-pump-') as folder:
    (Path(folder) / 'boot_pump_owns.inc').write_text(
        extract('static int candidate(') + '\n' +
        source[source.index('static int owns_now('):source.index('static void set_owns(')] + extract('static void set_owns('))
    (Path(folder) / 'boot_pump_tick.inc').write_text(pump)
    binary = Path(folder) / 'pump.exe'
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                    '-Werror', '-I', folder, '-I', str(runtime), str(here / 'test_boot_pump.c'), '-o', str(binary)], check=True)
    # Each case in its own process: the pump keeps "has owned the screen once" for the life of the player.
    for case in ('stall', 'throttled', 'late', 'busy', 'classic', 'owned'):
        subprocess.run([str(binary), case], check=True)
