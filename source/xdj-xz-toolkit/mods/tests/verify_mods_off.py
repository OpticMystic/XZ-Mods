"""Verify Issue #11 MODS OFF enum, UI layout, ARM compilation, and Linux runtime behavior."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ui'))
sys.path.insert(0, str(ROOT / 'pdb'))
sys.path.insert(0, str(ROOT.parent))


def run_portable(zig):
    # 1. Interface/settings/record-size acceptance (max record <= 1023 bytes).
    subprocess.run([sys.executable, str(ROOT / 'tests/verify_interface_settings.py'), '--zig', str(zig)], check=True)
    # 2. Shell core verdict + UI choices/overlap checks.
    subprocess.run([sys.executable, str(ROOT / 'verify_shell_runtime.py'), '--zig', str(zig)], check=True)
    subprocess.run([sys.executable, str(ROOT / 'tests/verify_feature_toggles.py'), '--zig', str(zig)], check=True)
    subprocess.run([sys.executable, str(ROOT / 'ui/verify.py'), '--zig', str(zig)], check=True)
    subprocess.run([sys.executable, str(ROOT / 'verify_classic_load.py'), '--zig', str(zig)], check=True)
    subprocess.run([sys.executable, '-m', 'unittest', 'builder.tests.test_current_settings', '-v'],
                   cwd=ROOT.parent, check=True)


def check_arm_objects(zig, folder):
    arm = [str(zig), 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9',
           '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', '-fPIC', '-fvisibility=hidden',
           '-pthread', '-DXZ_DIARY_VERSION="0.8.0"', '-c']
    targets = [
        'ui_runtime.c',
        'runtime.c',
        'classic_load.c',
        'shell_runtime_core.c',
        'ui/native_skin_runtime.c',
        'ui/native_raw_skin.c',
        'ui/native_window_keys.c',
        'ui/native_wave_runtime.c',
        'ui/layered_wave_runtime.c',
        'key/traffic.c',
    ]
    for rel in targets:
        obj = folder / (rel.replace('/', '_') + '.o')
        subprocess.run(arm + [str(ROOT / rel), '-o', str(obj)], check=True)
    print(f'PASS ARMv7 compile check ({len(targets)} modified runtime objects)')


def run_host_linux(folder):
    from ui_sources import UI_SOURCES
    s_bin = folder / 'test-settings-linux'
    subprocess.run([
        'gcc', '-std=c11', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-Wno-misleading-indentation', '-Wno-format-truncation',
        str(ROOT / 'tests/test_settings.c'), str(ROOT / 'settings.c'), str(ROOT / 'ui/beat_jump.c'),
        '-o', str(s_bin),
    ], check=True)
    subprocess.run([str(s_bin)], check=True)
    binary = folder / 'test-mods-off'
    sources = [
        ROOT / 'tests/test_mods_off.c',
        *(ROOT / 'ui' / name for name in UI_SOURCES),
        ROOT / 'ui/native_touch.c', ROOT / 'ui/stem_pads.c', ROOT / 'ui/beat_jump.c',
        ROOT / 'ui/wave_viewport.c', ROOT / 'ui/extra_detail.c', ROOT / 'ui/extra_lane.c',
        ROOT / 'ui/layered_wave.c',
        ROOT / 'settings.c', ROOT / 'usb_profile.c',
        ROOT / 'doom/native_bridge.c', ROOT / 'doom/wad_catalog.c',
        ROOT / 'ota/native_update.c',
        ROOT / 'audio/vendor/sha256/sha256.c',
        ROOT / 'pc_control/stems.c',
        *(ROOT / 'key' / name for name in ('music.c', 'control.c', 'browser.c', 'catalog.c', 'traffic.c')),
        *(ROOT / 'arcade' / name for name in ('arcade.c', 'render.c', 'input.c', 'clock.c', 'native_clock.c')),
        *(ROOT / 'kart' / name for name in ('xz_kart_input.c', 'xz_kart_runtime.c')),
        ROOT / 'recorder_poll.c', ROOT / 'recorder_state_stub.c',
    ]
    subprocess.run([
        'gcc', '-std=c11', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-Wno-misleading-indentation', '-Wno-format-truncation',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        *map(str, sources), '-pthread', '-ldl', '-lm', '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--zig', type=Path, help='Path to zig executable for portable and ARM compile checks')
    parser.add_argument('--host-linux', action='store_true', help='Run ASan/UBSan runtime suite on Linux gcc')
    args = parser.parse_args()
    if not args.zig and not args.host_linux:
        if sys.platform.startswith('linux') and shutil.which('gcc'):
            args.host_linux = True
        else:
            parser.error('--zig or --host-linux required')
    with tempfile.TemporaryDirectory(prefix='xz-mods-off-') as tmp:
        folder = Path(tmp)
        if args.zig:
            zig = args.zig.resolve()
            run_portable(zig)
            check_arm_objects(zig, folder)
        if args.host_linux or (sys.platform.startswith('linux') and shutil.which('gcc')):
            run_host_linux(folder)


if __name__ == '__main__':
    main()
