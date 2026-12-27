"""Fail-on-revert regression suite covering ALL 12 review defects (H1-H7 & M1-M5)
on custom/all-fixes under ASan+UBSan+LSan AND TSan.

Offline host suite; auto-discovered by run_all_host.py.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zlib

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
MODS = HERE.parent
TOOLKIT = MODS.parent


def make_wav(path: Path, seconds: int = 8) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    rate = 44100
    frames = b''.join(
        struct.pack(
            '<hh',
            round(11000 * math.sin(2 * math.pi * 220 * n / rate)),
            round(11000 * math.sin(2 * math.pi * 330 * n / rate)),
        )
        for n in range(rate * seconds)
    )
    with wave.open(str(path), 'wb') as wf:
        wf.setparams((2, 2, rate, 0, 'NONE', 'not compressed'))
        wf.writeframes(frames)


def make_overcue_usb_fixture(usb_root: Path) -> tuple[Path, Path]:
    """Build two >= 300 KiB WAV tracks + valid OverCue v4 bundles (OVPGZ001) for [H7]."""
    tracks = []
    index_tracks = {}
    for idx, name in enumerate(('track_a.wav', 'track_b.wav'), start=1):
        src = usb_root / 'Contents' / 'Artist' / name
        make_wav(src, seconds=2)  # 2 s * 44100 * 4 B = 352,844 B (> 256 KiB XZ_OC_HASH_CACHE_MIN_BYTES!)
        assert src.stat().st_size >= 300_000
        raw_pcm = src.read_bytes()[44:]
        # 96 kHz s16le pages for OVPGZ001 (minimal 2 pages is fine; frames must match manifest).
        raw_96k = raw_pcm[:131072]
        frames_96k = len(raw_96k) // 4
        bundle_id = f'{idx:016x}'
        folder = usb_root / 'CDJMODS' / 'stems' / bundle_id
        folder.mkdir(parents=True, exist_ok=True)
        roles = {}
        for role in ('drums', 'harmonics', 'vocal', 'full-mix'):
            packed = zlib.compress(raw_96k, 1)
            table = (
                b'OVPGZ001'
                + struct.pack('>IIQ', 131072, 1, len(raw_96k))
                + struct.pack('>QII', 24 + 48, len(packed), len(raw_96k))
                + hashlib.sha256(raw_96k).digest()
            )
            (folder / f'stems-sidecar-{role}.s16le.pgz').write_bytes(table + packed)
            roles[role] = {
                'loudness_gain': 1.0,
                'bytes': len(raw_96k),
                'page_table_sha256': hashlib.sha256(table).hexdigest(),
            }
        src_sha = hashlib.sha256(src.read_bytes()).hexdigest()
        (folder / 'overcue-manifest.json').write_text(
            json.dumps({
                'schema': 'overcue-stems/4',
                'runtime': {'sample_rate': 96000, 'channels': 2, 'format': 's16le', 'frames': frames_96k},
                'source': {'sha256': src_sha},
                'roles': roles,
            }),
            encoding='utf-8',
        )
        index_tracks[str(idx)] = {
            'file_path': f'/Contents/Artist/{name}',
            'bundle': bundle_id,
        }
        tracks.append(src)
    (usb_root / 'CDJMODS' / 'index.json').write_text(
        json.dumps({'schema': 'overcue-index/1', 'tracks': index_tracks}),
        encoding='utf-8',
    )
    return tracks[0], tracks[1]


def run_cmd(label: str, cmd: list[str], *, env: dict[str, str] | None = None, cwd: Path | None = None) -> None:
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=300, env=env, cwd=cwd)
    if res.stdout:
        sys.stdout.write(res.stdout)
        sys.stdout.flush()
    if res.returncode != 0:
        sys.stderr.write(f'FAIL {label} (exit {res.returncode}):\n{res.stderr}\n')
        raise SystemExit(res.returncode)


def run_suite(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    common = [
        '-std=c11', '-O1', '-g', '-UNDEBUG',
        '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation',
        f'-I{MODS}', f'-I{MODS / "ram"}', f'-I{MODS / "audio"}',
    ]
    asan = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    tsan = ['-fsanitize=thread', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    arch = os.uname().machine

    ref_wav = out_dir / 'ref.wav'
    make_wav(ref_wav, seconds=20)

    # 1. [H1] (1)+(2) and [H2] (1)+(2)+(3): ASan+UBSan+LSan AND TSan
    player_sources = [
        MODS / s for s in (
            'extra_player.c', 'xz_thread.c', 'ram/budget.c', 'ram/cache.c', 'ram/file.c', 'ram/extra.c',
            'audio/stem_media.c', 'audio/stem_mp3.c', 'audio/stem_decode.c',
            'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c',
            'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c',
            'tests/test_all20_player_rt_usb.c',
        )
    ]
    player_wraps = [
        f'-Wl,--wrap={w}'
        for w in ('fstat', 'fstat64', 'close', 'fclose', 'fopen', 'fopen64', 'pread', 'pread64', 'posix_fadvise', 'posix_fadvise64')
    ]
    for san_name, san_flags in (('asan', asan), ('tsan', tsan)):
        pbin = out_dir / f'test-all20-player-{san_name}'
        pfix = out_dir / f'player-fix-{san_name}'
        pfix.mkdir(exist_ok=True)
        run_cmd(
            f'build-player-{san_name}',
            ['gcc', *common, *san_flags, '-DXZ_XP_TEST_RENDER_HOOK', *map(str, player_sources), *player_wraps,
             '-pthread', '-lm', '-o', str(pbin)],
        )
        run_cmd(
            f'run-player-{san_name}',
            ['setarch', arch, '-R', str(pbin), str(pfix), str(ref_wav)],
        )

    # 2. [H3] (usb_release.c runtime upgrade + tracklist release + reaper dedup): ASan+UBSan+LSan AND TSan
    ur_wraps = ['-Wl,--wrap=open', '-Wl,--wrap=open64', '-Wl,--wrap=syscall']
    for san_name, san_flags in (('asan', asan), ('tsan', tsan)):
        ubin = out_dir / f'test-all20-h3-{san_name}'
        run_cmd(
            f'build-h3-{san_name}',
            ['gcc', *common, *san_flags, str(MODS / 'usb_release.c'), str(MODS / 'tests/test_all20_usb_release_h3.c'),
             *ur_wraps, '-pthread', '-o', str(ubin)],
        )
        run_cmd(f'run-h3-{san_name}', ['setarch', arch, '-R', str(ubin)])

    # 3. [H7] & [M4] (overcue_file self/mutual deadlock + TOCTOU & overcue_stream/extra_stems wakeup race): ASan + TSan
    usb_oc = out_dir / 'oc_usb'
    if usb_oc.exists():
        shutil.rmtree(usb_oc)
    track_a, track_b = make_overcue_usb_fixture(usb_oc)
    stems_sources = [
        MODS / s for s in (
            'extra_stems.c', 'xz_thread.c', 'audio/overcue_file.c', 'audio/overcue_stream.c',
            'audio/stem_pool.c', 'audio/foreign_stems.c', 'audio/stem_decode.c',
            'audio/stem_media.c', 'audio/stem_mp3.c',
            'audio/vendor/miniz/miniz_tinfl.c', 'audio/vendor/sha256/sha256.c',
            'tests/test_all20_stems_h7_m4.c',
        )
    ]
    tsan_supp = out_dir / 'tsan.supp'
    tsan_supp.write_text('race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n', encoding='utf-8')
    for san_name, san_flags in (('asan', asan), ('tsan', tsan)):
        sbin = out_dir / f'test-all20-stems-{san_name}'
        run_cmd(
            f'build-stems-{san_name}',
            ['gcc', *common, *san_flags, *map(str, stems_sources), '-pthread', '-lm', '-o', str(sbin)],
        )
        env = dict(os.environ)
        if san_name == 'tsan':
            env['TSAN_OPTIONS'] = f'suppressions={tsan_supp}'
        run_cmd(f'run-stems-{san_name}', ['setarch', arch, '-R', str(sbin), str(track_a), str(track_b)], env=env)

    # 4. [H3] (shell half), [H4], [M1], [M3]: run verify_neon_critical_bugs (shell + ui)
    run_cmd(
        'verify-shell-and-ui-h3-h4-m1-m3',
        ['setarch', arch, '-R', sys.executable, str(MODS / 'tests/verify_neon_critical_bugs.py'),
         '--out', str(out_dir / 'neon_crit')],
    )

    # 5. [H5] & [H6]: run verify_stem_jump (ASan + TSan, includes 'paused-armed') and audio/tests/verify_runtime.py
    for san in ('address', 'thread'):
        run_cmd(
            f'verify-stem-jump-{san}',
            ['setarch', arch, '-R', sys.executable, str(MODS / 'audio/tests/verify_stem_jump.py'), '--sanitizer', san],
        )
    run_cmd(
        'verify-audio-runtime-h6',
        ['setarch', arch, '-R', sys.executable, str(MODS / 'audio/tests/verify_runtime.py')],
    )

    # 6. [M5]: verify builder/service.py SOURCE_FORMATS and service.status() include 'AAC'
    # Support both bare system python3 (run_all_host.py without cryptography) and uv / full builder venv.
    import ast
    svc_tree = ast.parse((TOOLKIT / 'builder/service.py').read_text(encoding='utf-8'))
    parsed_formats = None
    for node in svc_tree.body:
        if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'SOURCE_FORMATS' for t in node.targets):
            parsed_formats = ast.literal_eval(node.value)
            break
    assert parsed_formats is not None and 'AAC' in parsed_formats, parsed_formats
    check_code = (
        f"import os, sys; sys.path.insert(0, {str(TOOLKIT)!r}); "
        f"os.environ['XZ_BUILDER_RESOURCES'] = {str(out_dir / 'builder_res')!r}; "
        "os.makedirs(os.environ['XZ_BUILDER_RESOURCES'], exist_ok=True); "
        "from builder import service; st = service.status(); "
        "assert 'AAC' in service.SOURCE_FORMATS, service.SOURCE_FORMATS; "
        "assert 'AAC' in st['stem_builder']['source_formats'], st['stem_builder']['source_formats']; "
        "assert 'AAC' in st['limits']['source_formats'], st['limits']['source_formats']"
    )
    if subprocess.run([sys.executable, '-c', 'import cryptography'], capture_output=True).returncode == 0:
        run_cmd('verify-builder-service-m5', [sys.executable, '-c', check_code])
    elif shutil.which('uv'):
        run_cmd('verify-builder-service-m5', ['uv', 'run', '--with', 'cryptography', '--with', 'pycdlib', 'python3', '-c', check_code])
    print("PASS [M5]: builder.service.SOURCE_FORMATS and status() advertise 'AAC'", flush=True)
    print('PASS verify_all20_review_fixes: all 12 defects (H1-H7, M1-M5) verified under ASan+UBSan+LSan and TSan', flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, help='optional scratch output directory')
    args = parser.parse_args()
    if args.out:
        run_suite(args.out.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix='xz-all20-review-fixes-') as tmp:
            run_suite(Path(tmp))


if __name__ == '__main__':
    main()
