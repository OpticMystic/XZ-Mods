"""Host ASan/UBSan verification for smooth display rendering and zero-flash UI transitions."""
from pathlib import Path
import argparse
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
MODS = HERE.parent
UI = MODS / 'ui'
SHELL = MODS / 'shell'
sys.path.insert(0, str(UI))
from ui_sources import UI_SOURCES  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--zig', type=Path, help='Optional zig executable (uses gcc if omitted)')
    args = parser.parse_args()
    cc = [str(args.zig), 'cc'] if args.zig else ['gcc']

    with tempfile.TemporaryDirectory(prefix='xz-smooth-') as tmp:
        # 0. The INFO page redraws every 100 ms and its build sets no float flags: keep float out of it altogether.
        subprocess.run([
            *cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
            *([] if args.zig else ['-Wno-format-truncation']),
            '-mgeneral-regs-only', '-c', str(SHELL / 'shell_info.c'), '-o', str(Path(tmp) / 'shell_info.o'),
        ], check=True)
        print('PASS shell_info.c builds with floating point forbidden')

        # 1. Bit-exact rendering & shell_model fast-settings tests
        render_bin = Path(tmp) / 'test_smooth_rendering'
        render_sources = [
            HERE / 'test_smooth_rendering.c',
            MODS / 'shell_model.c',
            SHELL / 'shell.c', SHELL / 'shell_draw.c', SHELL / 'shell_play.c', SHELL / 'shell_wave.c',
            SHELL / 'shell_browse.c', SHELL / 'shell_source.c', SHELL / 'shell_settings.c', SHELL / 'shell_info.c',
            UI / 'ui_draw.c', UI / 'deck_view.c', UI / 'route_card.c', UI / 'ram_notice.c',
            UI / 'rec_mark.c', UI / 'menu_key.c', UI / 'pictures.c', UI / 'cable_anim.c',
            UI / 'ui_about.c',
            MODS / 'key/music.c',
        ]
        subprocess.run([
            *cc, '-std=c11', '-ffp-contract=off', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
            '-Wno-misleading-indentation', *([] if args.zig else ['-Wno-format-truncation']),
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-I' + str(MODS), '-I' + str(SHELL), '-I' + str(UI),
            *map(str, render_sources), '-lm', '-o', str(render_bin),
        ], check=True)
        subprocess.run([str(render_bin)], check=True)

        # 2. Zero-flash MODS->MODERN transition & syscall-storm elimination tests
        trans_bin = Path(tmp) / 'test_smooth_transitions'
        trans_sources = [
            HERE / 'test_smooth_transitions.c',
            *(UI / name for name in UI_SOURCES),
            UI / 'native_touch.c', UI / 'stem_pads.c', UI / 'beat_jump.c', UI / 'wave_viewport.c',
            MODS / 'settings.c', MODS / 'usb_profile.c',
            MODS / 'doom/native_bridge.c', MODS / 'doom/wad_catalog.c', MODS / 'ota/native_update.c',
            UI / 'extra_detail.c', UI / 'extra_lane.c', UI / 'layered_wave.c',
            MODS / 'key/music.c', MODS / 'key/control.c', MODS / 'key/browser.c',
            MODS / 'key/catalog.c', MODS / 'key/traffic.c',
            MODS / 'arcade/arcade.c', MODS / 'arcade/render.c', MODS / 'arcade/input.c',
            MODS / 'arcade/clock.c', MODS / 'arcade/native_clock.c',
            MODS / 'audio/vendor/sha256/sha256.c', MODS / 'pc_control/stems.c',
            MODS / 'kart/xz_kart_input.c', MODS / 'kart/xz_kart_runtime.c',
            MODS / 'recorder_poll.c', MODS / 'recorder_state_stub.c',
        ]
        subprocess.run([
            'gcc', '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
            '-Wno-misleading-indentation', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-I' + str(UI), '-I' + str(MODS),
            *map(str, trans_sources), '-pthread', '-ldl', '-lm', '-o', str(trans_bin),
        ], check=True)
        subprocess.run([str(trans_bin)], check=True)


if __name__ == '__main__':
    main()
