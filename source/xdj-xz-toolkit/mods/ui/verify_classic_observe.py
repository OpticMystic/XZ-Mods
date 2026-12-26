"""The receiver's per-flip and per-blank questions read nothing of the player while CLASSIC is closed.
Builds test_classic_observe.c with the real ui_runtime.c and stock_dialog.c (sources as verify_interface_window.py)
and runs it with ASan/UBSan on a Linux host. Offline."""
from pathlib import Path
import subprocess
import sys
import tempfile
from ui_sources import UI_SOURCES

HERE=Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='xz-classic-observe-') as temporary:
    binary=Path(temporary)/'classic-observe'
    sources=[HERE/'test_classic_observe.c',*(HERE/name for name in UI_SOURCES),HERE/'native_touch.c',HERE/'stem_pads.c',HERE/'beat_jump.c',HERE/'wave_viewport.c',HERE.parent/'settings.c',HERE.parent/'usb_profile.c',HERE.parent/'doom/native_bridge.c',HERE.parent/'doom/wad_catalog.c',HERE.parent/'ota/native_update.c']
    sources += [HERE/name for name in ('extra_detail.c','extra_lane.c','layered_wave.c')]
    sources += [HERE.parent/'key'/name for name in ('music.c','control.c','browser.c','catalog.c','traffic.c')]
    sources += [HERE.parent/'arcade'/name for name in ('arcade.c','render.c','input.c','clock.c','native_clock.c')]
    sources += [HERE.parent/'audio/vendor/sha256/sha256.c',HERE.parent/'pc_control/stems.c']
    sources += [HERE.parent/'kart'/name for name in ('xz_kart_input.c','xz_kart_runtime.c')]
    sources += [HERE.parent/'recorder_poll.c',HERE.parent/'recorder_state_stub.c']
    subprocess.run(['gcc','-std=c11','-O1','-g','-UNDEBUG','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',*map(str,sources),'-pthread','-ldl','-lm','-o',str(binary)],check=True)
    sys.exit(subprocess.run([str(binary)]).returncode)
