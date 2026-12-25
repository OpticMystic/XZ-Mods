"""CLASSIC reports every pixel it paints (xz_mods_overlay_rects_v1), so the receiver can flip only what changed.
Host ASan/UBSan run of the real ui_runtime.c renderer over a captured stock play frame. Offline."""
from pathlib import Path
import gzip
import subprocess
import sys
import tempfile

MODS = Path(__file__).resolve().parents[1]
UI = MODS / 'ui'
sys.path.insert(0, str(UI))
from ui_sources import UI_SOURCES  # noqa: E402

SOURCES = [MODS / 'tests/test_classic_overlay_rects.c', *(UI / n for n in UI_SOURCES),
           *(UI / n for n in ('native_touch.c', 'stem_pads.c', 'beat_jump.c', 'wave_viewport.c')),
           *(MODS / 'key' / n for n in ('music.c', 'control.c', 'browser.c', 'catalog.c', 'traffic.c')),
           *(MODS / 'arcade' / n for n in ('arcade.c', 'render.c', 'input.c', 'clock.c', 'native_clock.c')),
           *(MODS / n for n in ('settings.c', 'usb_profile.c', 'doom/native_bridge.c', 'doom/wad_catalog.c',
                                'ota/native_update.c', 'audio/vendor/sha256/sha256.c', 'pc_control/stems.c',
                                'kart/xz_kart_input.c', 'kart/xz_kart_runtime.c',
                                'recorder_poll.c', 'recorder_state_stub.c'))]

with tempfile.TemporaryDirectory(prefix='xz-overlay-rects-') as folder:
    binary, frame = Path(folder) / 'rects', Path(folder) / 'play.rgb565'
    subprocess.run(['gcc', '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                    '-Wno-misleading-indentation', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(UI), '-I' + str(MODS), *map(str, SOURCES), '-pthread', '-ldl', '-lm',
                    '-o', str(binary)], check=True)
    frame.write_bytes(gzip.decompress((UI / 'key_strip_classic_play.rgb565.gz').read_bytes()))
    subprocess.run([str(binary), str(frame)], check=True)
