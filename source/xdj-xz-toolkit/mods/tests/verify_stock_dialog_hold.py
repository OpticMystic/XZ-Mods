"""The stock-window observation is not repeated for every Flip, window unlock and paint of one CLASSIC frame.

  python verify_stock_dialog_hold.py [--zig ZIG]
Runs test_stock_dialog_hold.c over the real stock_dialog.c with ASan/UBSan (gcc, or zig cc with UBSan when --zig is
given), once with the shipped hold and once with XZ_STOCK_DIALOG_HOLD_US=0, and checks that the unit's runtime
supplies the clock the hold needs."""
from pathlib import Path
import argparse
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
mods = here.parent

# Without xz_stock_dialog_clock_us the hold is silently off: the unit's runtime must define it, and both callers
# on the stock interface thread's hot paths must go through the held observation.
assert re.search(r'^uint64_t xz_stock_dialog_clock_us\(void\) \{', (mods / 'runtime.c').read_text(), re.M)
dialog = (mods / 'stock_dialog.c').read_text()
assert 'int xz_stock_dialog_active(void){return held_state().window!=0;}' in dialog
assert re.search(r'unsigned xz_stock_counter_ids\(uint32_t out\[2\]\)\{\s*struct xz_stock_dialog_state s=held_state\(\);', dialog)
assert len(re.findall(r'poll_state\(\)', dialog)) == 3, 'held_state is the only caller of poll_state'

with tempfile.TemporaryDirectory(prefix='xz-dialog-hold-') as folder:
    compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
    for name, define in (('hold', []), ('none', ['-DXZ_STOCK_DIALOG_HOLD_US=0'])):
        binary = Path(folder) / (name + '.exe')
        subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=c11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra',
                        '-Werror', '-Wno-misleading-indentation', *define, '-I', str(mods), str(here / 'test_stock_dialog_hold.c'), '-pthread',
                        '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
