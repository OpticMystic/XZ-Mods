"""A key master published during a model refresh stays current: the real UI runtime on a Linux host (ASan/UBSan)."""
from pathlib import Path
import subprocess
import tempfile
import sys
from ui_sources import UI_SOURCES

HERE=Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='xz-classic-master-age-') as temporary:
    binary=Path(temporary)/'controls'
    # The stock interface thread's decision to redraw stock's whole screen, as native_skin_runtime.c makes it.
    skin=(HERE/'native_skin_runtime.c').read_text()
    start=skin.index('static int browse_redraw_due(void){')
    (Path(temporary)/'browse_redraw_source.inc').write_text(skin[start:skin.index('\n}\n',start)+3])
    hook=skin[skin.index('static int event_hook(void *self){'):]
    hook=hook[:hook.index('\n}\n')]
    assert ' if(browse_redraw_due())native_repaint();' in hook and 'xz_key_browser_repaint' not in hook
    sources=[HERE/'test_classic_master_age.c',*(HERE/name for name in UI_SOURCES),HERE/'native_touch.c',HERE/'stem_pads.c',HERE/'beat_jump.c',HERE/'wave_viewport.c',HERE.parent/'settings.c',HERE.parent/'usb_profile.c',HERE.parent/'doom/native_bridge.c',HERE.parent/'doom/wad_catalog.c',HERE.parent/'ota/native_update.c']
    sources += [HERE/name for name in ('extra_detail.c','extra_lane.c','layered_wave.c')]
    sources += [HERE.parent/'key'/name for name in ('music.c','control.c','browser.c','catalog.c','traffic.c')]
    sources += [HERE.parent/'arcade'/name for name in ('arcade.c','render.c','input.c','clock.c','native_clock.c')]
    sources += [HERE.parent/'audio/vendor/sha256/sha256.c',HERE.parent/'pc_control/stems.c']
    sources += [HERE.parent/'kart'/name for name in ('xz_kart_input.c','xz_kart_runtime.c')]
    # The REC mark reads the recorder through the shared poller; on the host the stand-in state.
    sources += [HERE.parent/'recorder_poll.c',HERE.parent/'recorder_state_stub.c']
    subprocess.run(['gcc','-std=c11','-O1','-UNDEBUG','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',temporary,*map(str,sources),'-pthread','-ldl','-lm','-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
