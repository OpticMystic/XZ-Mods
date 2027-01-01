"""ASan/UBSan and TSan regression suite for the 9 C critical bugs from xz-neon-sweep3:
  1. extra_player.c retire() OOB d->retired[8] / retired_overflow + USB STOP/pull
  2. shell_runtime.c my_settings_save format-string crash on '%'-containing DJ Profile names
  3. shell_library.c concurrent xz_shlib_open static count_nodes qsort race (ASan/UBSan + TSan)
  4. settings.c / settings_internal.c / sdk/xz_sdk_package.c getmntent_r thread safety (ASan/UBSan + TSan + symbol check)
  5. runtime.c xz_runtime_deck_global_input missing xz_deck_select_feedback on 0x410a tempo fader
  6. LOAD LOCK on Decks 3/4 across Classic UI, Instant Doubles, Track Search, Pro DJ Link, and held-platter Modern UI
  7. ui_runtime.c CLASSIC play_key composite_frame blackout (xz_mods_visible_v1 == 0 + overlay rect)
  8. ui_runtime.c opening Key Setup from inside MODS invisible modal deadlock
  9. ui_runtime.c holding MENU in CLASSIC during built-in games leaving game hijacking controls
Offline host suite; auto-discovered by run_all_host.py.
"""
import argparse
import os
import platform
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
MODS = HERE.parent


def run_suite(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(MODS))
    sys.path.insert(0, str(MODS / 'pdb'))
    sys.path.insert(0, str(MODS / 'ui'))
    sys.path.insert(0, str(MODS / 'shell'))

    from extra_player_fixtures import fixtures as make_audio_fixtures
    from make_fixture import make as make_small_pdb
    from make_large_export import make_shaped as make_shaped_pdb
    from ui_sources import UI_SOURCES
    from shell_sources import SHELL_SOURCES

    media_dir = out_dir / 'media'
    media_dir.mkdir(exist_ok=True)
    make_audio_fixtures(media_dir)

    pdb_small = out_dir / 'small.pdb'
    pdb_large = out_dir / 'large.pdb'
    pdb_small.write_bytes(make_small_pdb())
    pdb_large.write_bytes(make_shaped_pdb(240))

    common = [
        '-std=c11', '-O1', '-g', '-UNDEBUG',
        '-ffunction-sections', '-fdata-sections',
        '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation',
        f'-I{MODS}',
    ]
    asan = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    tsan = ['-fsanitize=thread', '-fno-sanitize-recover=all']

    def build_and_run(name: str, cmd_build: list[str], cmd_run: list[str], env: dict[str, str] | None = None) -> None:
        r = subprocess.run(cmd_build, capture_output=True, text=True, timeout=300)
        if r.returncode:
            sys.stderr.write(f'BUILD FAIL {name}:\n{r.stdout}{r.stderr}\n')
            raise SystemExit(r.returncode)
        r2 = subprocess.run(cmd_run, capture_output=True, text=True, timeout=180, env=env)
        sys.stdout.write(r2.stdout)
        if r2.returncode:
            sys.stderr.write(f'RUN FAIL {name} (exit {r2.returncode}):\n{r2.stderr}\n')
            raise SystemExit(r2.returncode)

    # 2, 6, A3-1, A3-3 (shell): DJ Profile %-format string + hub slot_display_name + stick_seen + LOAD LOCK publication
    shell_bin = out_dir / 'test-neon-shell'
    shell_units = [
        MODS / 'tests/test_neon_shell_bugs.c',
        MODS / 'shell_runtime_core.c', MODS / 'shell_model.c', MODS / 'shell_library.c',
        MODS / 'usb_folders.c', MODS / 'usb_file_info.c', MODS / 'shell_playlists.c',
        MODS / 'shell_mysettings.c', MODS / 'my_settings.c', MODS / 'shell_analysis.c',
        MODS / 'shell_utility.c', MODS / 'pdb/pdb.c', MODS / 'onelib/onelib.c', MODS / 'onelib/onelib_crypto.c',
        MODS / 'usb_stock.c',
        MODS / 'ui/layered_wave_source.c', MODS / 'ui/layered_wave.c',
        *(MODS / 'shell' / s for s in SHELL_SOURCES),
    ]
    build_and_run(
        'shell-asan',
        ['gcc', *common, *asan, '-Wl,--gc-sections', *map(str, shell_units), '-pthread', '-lm', '-o', str(shell_bin)],
        [str(shell_bin), str(pdb_small)],
    )

    # 5: runtime.c tempo fader feedback on 0x410a
    tempo_bin = out_dir / 'test-neon-tempo'
    build_and_run(
        'tempo-asan',
        ['gcc', *common, *asan, '-Wl,--gc-sections', str(MODS / 'tests/test_neon_runtime_tempo.c'), '-pthread', '-lm', '-o', str(tempo_bin)],
        [str(tempo_bin)],
    )

    # 3 & 4: Concurrency (xz_shlib_open qsort + getmntent_r across settings/settings_internal/sdk) under ASan+UBSan AND TSan,
    # plus symbol verification that zero non-reentrant getmntent symbols remain in production objects.
    conc_units = [
        MODS / 'tests/test_neon_concurrency.c',
        MODS / 'shell_library.c', MODS / 'usb_folders.c', MODS / 'usb_file_info.c',
        MODS / 'shell_playlists.c', MODS / 'pdb/pdb.c',
        MODS / 'onelib/onelib.c', MODS / 'onelib/onelib_crypto.c',
        MODS / 'audio/vendor/sha256/sha256.c',
        *(MODS / 'shell' / s for s in SHELL_SOURCES),
    ]
    scratch_asan = out_dir / 'conc-scratch-asan'
    scratch_asan.mkdir(exist_ok=True)
    conc_asan_bin = out_dir / 'test-neon-concurrency-asan'
    build_and_run(
        'concurrency-asan',
        ['gcc', *common, *asan, '-Wl,--gc-sections', *map(str, conc_units), '-pthread', '-lm', '-o', str(conc_asan_bin)],
        [str(conc_asan_bin), str(scratch_asan), str(pdb_small), str(pdb_large)],
    )

    scratch_tsan = out_dir / 'conc-scratch-tsan'
    scratch_tsan.mkdir(exist_ok=True)
    conc_tsan_bin = out_dir / 'test-neon-concurrency-tsan'
    build_and_run(
        'concurrency-tsan',
        ['gcc', *common, *tsan, '-Wl,--gc-sections', *map(str, conc_units), '-pthread', '-lm', '-o', str(conc_tsan_bin)],
        ['setarch', platform.machine().lower().replace('amd64','x86_64').replace('arm64','aarch64'), '-R', str(conc_tsan_bin), str(scratch_tsan), str(pdb_small), str(pdb_large)],
    )

    for src in ('settings.c', 'settings_internal.c', 'sdk/xz_sdk_package.c'):
        obj = out_dir / (Path(src).stem + '.o')
        subprocess.run(['gcc', *common, '-c', str(MODS / src), '-o', str(obj)], check=True)
        nm = subprocess.run(['nm', '-u', str(obj)], capture_output=True, text=True, check=True).stdout
        symbols = {line.strip().split()[-1].split('@')[0] for line in nm.splitlines() if line.strip()}
        assert 'getmntent' not in symbols, f'{src} still references non-reentrant getmntent!'
        assert 'getmntent_r' in symbols, f'{src} missing getmntent_r!'

    # 7, 8, 9: CLASSIC play_key composite blackout, MODS Key Setup deadlock, CLASSIC game MENU hold
    ui_bin = out_dir / 'test-neon-ui'
    ui_units = [
        MODS / 'tests/test_neon_ui_bugs.c',
        *(MODS / 'ui' / name for name in UI_SOURCES),
        MODS / 'ui/native_touch.c', MODS / 'ui/stem_pads.c', MODS / 'ui/beat_jump.c', MODS / 'ui/wave_viewport.c',
        MODS / 'ui/extra_detail.c', MODS / 'ui/extra_lane.c', MODS / 'ui/layered_wave.c',
        MODS / 'settings.c', MODS / 'usb_profile.c', MODS / 'games_gate.c',
        MODS / 'doom/native_bridge.c', MODS / 'doom/wad_catalog.c', MODS / 'ota/native_update.c',
        *(MODS / 'key' / name for name in ('music.c', 'control.c', 'browser.c', 'catalog.c', 'traffic.c')),
        *(MODS / 'arcade' / name for name in ('arcade.c', 'render.c', 'input.c', 'clock.c', 'native_clock.c')),
        MODS / 'audio/vendor/sha256/sha256.c', MODS / 'pc_control/stems.c',
        MODS / 'kart/xz_kart_input.c', MODS / 'kart/xz_kart_runtime.c',
        MODS / 'recorder_poll.c', MODS / 'recorder_state_stub.c',
    ]
    build_and_run(
        'ui-asan',
        ['gcc', *common, *asan, '-Wl,--gc-sections', *map(str, ui_units), '-pthread', '-ldl', '-lm', '-o', str(ui_bin)],
        [str(ui_bin)],
    )

    # Carb-sweep3 & Fable-audit3 (A3-2 crash_record, Fable #4 usb_release, Fable #1 djlink LOAD LOCK, Fable #12 & A3-4 Doom)
    cf_dir = out_dir / 'carb-fable'
    cf_dir.mkdir(exist_ok=True)
    doom_stub_src = cf_dir / 'stub_doom.c'
    doom_stub_src.write_text(
        '#define _POSIX_C_SOURCE 200809L\n'
        '#include <dirent.h>\n'
        '#include <fcntl.h>\n'
        '#include <stdio.h>\n'
        '#include <stdlib.h>\n'
        '#include <string.h>\n'
        '#include <unistd.h>\n'
        'int main(void) {\n'
        ' const char *out = getenv("XZ_TEST_DOOM_REPORT");\n'
        ' if (!out) return 2;\n'
        ' DIR *d = opendir("/proc/self/fd");\n'
        ' if (!d) return 3;\n'
        ' int dfd = dirfd(d), n = 0;\n'
        ' char buf[256];\n'
        ' struct dirent *e;\n'
        ' while ((e = readdir(d)) != NULL) {\n'
        '  char *end = NULL; long fd = strtol(e->d_name, &end, 10);\n'
        '  if (e->d_name[0] >= \'0\' && e->d_name[0] <= \'9\' && !*end && fd >= 3 && fd != dfd)\n'
        '   n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%s%ld", n ? "," : "", fd);\n'
        ' }\n'
        ' closedir(d);\n'
        ' int f = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0600);\n'
        ' if (f < 0) return 4;\n'
        ' ssize_t w = n > 0 ? write(f, buf, (size_t)n) : 0;\n'
        ' close(f);\n'
        ' return w < 0 ? 5 : 0;\n'
        '}\n',
        encoding='utf-8',
    )
    subprocess.run(['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', str(doom_stub_src), '-o', str(cf_dir / 'xz-doom')], check=True)
    cf_bin = out_dir / 'test-neon-carb-fable'
    cf_defs = [
        f'-DCRASH_LOG="{cf_dir / "xz-crash.log"}"',
        f'-DXZ_GAME_INPUT_PATH="{cf_dir / "xz-doom-input-v2"}"',
        f'-DXZ_DOOM_BINARY_PATH="{cf_dir / "xz-doom"}"',
    ]
    cf_env = dict(os.environ, ASAN_OPTIONS='handle_segv=0:allow_user_segv_handler=1')
    build_and_run(
        'carb-fable-asan',
        [
            'gcc', *common, *asan, *cf_defs, '-Wl,--gc-sections',
            str(MODS / 'tests/test_neon_carb_fable.c'),
            str(MODS / 'key/music.c'),
            str(MODS / 'audio/vendor/sha256/sha256.c'),
            '-pthread', '-lm', '-o', str(cf_bin),
        ],
        [str(cf_bin), str(cf_dir)],
        env=cf_env,
    )

    # 1, 6, Fable #2: Player retire overflow + USB STOP + LOAD LOCK + non-blocking playing deck source_gone
    player_bin = out_dir / 'test-neon-player'
    player_units = [
        MODS / 'tests/test_neon_player_bugs.c',
        MODS / 'key/keyshift.c', MODS / 'key/music.c', MODS / 'key/control.c',
        MODS / 'anlz_extra.c', MODS / 'shell_analysis.c', MODS / 'shell_runtime_core.c',
        MODS / 'sync_link_runtime.c',
        MODS / 'ui/layered_wave_source.c', MODS / 'ui/layered_wave.c',
        MODS / 'ui/extra_lane.c', MODS / 'ui/wave_viewport.c', MODS / 'ui/ui_draw.c',
        MODS / 'audio/stem_media.c', MODS / 'audio/stem_mp3.c', MODS / 'audio/stem_decode.c',
    ]
    build_and_run(
        'player-asan',
        ['gcc', *common, *asan, '-Wl,--gc-sections', *map(str, player_units), '-pthread', '-lm', '-o', str(player_bin)],
        [str(player_bin), str(media_dir)],
    )
    print('PASS verify_neon_critical_bugs: all Neon + Carb + Fable bugs verified under ASan/UBSan + TSan', flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, help='optional output directory')
    args = parser.parse_args()
    if args.out:
        run_suite(args.out.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix='xz-neon-critical-') as tmp:
            run_suite(Path(tmp))


if __name__ == '__main__':
    main()
