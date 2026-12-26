"""Cross-feature integration QA regression verification (ASan+UBSan and TSan).

Runs:
  - tests/test_history_step.c (10-slot multi-guest USB hub 60s history registration)
  - tests/test_carbon_integration_qa.c (100k-beat PQTZ clamp, sda1/sda10 OverCue cache boundary,
    file_align s->media FD release on USB STOP, hub sibling drive isolation in extra_stems,
    and extra_player stem_hint memory-cue/active-loop anchors)
"""
import argparse
import array
import hashlib
import json
import os
import random
import shlex
import struct
import subprocess
import sys
import tempfile
import wave
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODS = HERE.parent
sys.path.insert(0, str(MODS / 'audio/tests'))
from flac_fixture import repack  # noqa: E402

LONG_FRAMES = 44100 * 50
QA_SOURCES = [
    'extra_player.c', 'extra_stems.c', 'key/keyshift.c', 'key/music.c', 'key/control.c',
    'deck_select.c', 'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c',
    'ui/layered_wave.c', 'audio/overcue_file.c', 'audio/stem_decode.c',
    'audio/overcue_stream.c', 'audio/stem_pool.c', 'audio/foreign_stems.c',
    'audio/stem_media.c', 'audio/stem_mp3.c', 'audio/vendor/miniz/miniz_tinfl.c',
    'audio/vendor/sha256/sha256.c', 'tests/test_carbon_integration_qa.c',
]
HIST_SOURCES = ['shell_runtime_core.c', 'tests/test_history_step.c']
SUPPRESSED = 'race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n'


def make_long_bundle(stick_root: Path):
    rng = random.Random(71)
    parts = []
    for _ in range(3):
        noise = array.array('h')
        noise.frombytes(rng.randbytes(LONG_FRAMES * 4))
        parts.append(array.array('h', (v >> 3 for v in noise)))
    full_pcm = array.array('h', (sum(v) for v in zip(*parts)))
    source = stick_root / 'Contents/a/full.wav'
    source.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(source), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(full_pcm.tobytes())
    folder = stick_root / 'CDJMODS/stems/0123456789abcdef'
    folder.mkdir(parents=True, exist_ok=True)
    roles = {}
    for role, pcm in (('drums', parts[0]), ('harmonics', parts[1]), ('vocal', parts[2]), ('full-mix', full_pcm)):
        raw = pcm.tobytes()
        pages = [raw[i:i + 131072] for i in range(0, len(raw), 131072)]
        packed = [zlib.compress(page, 0) for page in pages]
        offset = 24 + 48 * len(pages)
        table = b'OVPGZ001' + struct.pack('>IIQ', 131072, len(pages), len(raw))
        for page, part in zip(pages, packed):
            table += struct.pack('>QII', offset, len(part), len(page)) + hashlib.sha256(page).digest()
            offset += len(part)
        (folder / f'stems-sidecar-{role}.s16le.pgz').write_bytes(table + b''.join(packed))
        roles[role] = {
            'loudness_gain': 1,
            'bytes': len(raw),
            'page_table_sha256': hashlib.sha256(table).hexdigest(),
        }
    (stick_root / 'CDJMODS/index.json').write_text(json.dumps({
        'schema': 'overcue-index/1',
        'tracks': {'1': {'file_path': '/Contents/a/full.wav', 'bundle': folder.name}},
    }))
    (folder / 'overcue-manifest.json').write_text(json.dumps({
        'schema': 'overcue-stems/4',
        'runtime': {'sample_rate': 96000, 'channels': 2, 'format': 's16le', 'frames': len(raw) // 4},
        'source': {'sha256': hashlib.sha256(source.read_bytes()).hexdigest()},
        'roles': roles,
    }))
    repack(source, folder, rate=44100)
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='gcc')
    args = parser.parse_args()
    cc = shlex.split(args.cc)
    base_flags = [
        '-std=c11', '-g', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-ffunction-sections', '-fdata-sections',
        '-Wno-misleading-indentation', '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS',
        '-DXZ_OC_FLAT_FLOOR=2', '-I' + str(MODS), '-I' + str(MODS / 'audio'), '-pthread',
    ]
    sanitizers = [
        ('ASan+UBSan', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], []),
        ('TSan', ['-fsanitize=thread', '-fno-pie', '-no-pie'], ['setarch', 'x86_64', '-R']),
    ]
    with tempfile.TemporaryDirectory(prefix='xz-carbon-qa-') as tmp:
        root = Path(tmp)
        stick_a = root / 'hub_usb1/sda1'
        stick_b = root / 'hub_usb1/sdb1'
        stick_b.mkdir(parents=True, exist_ok=True)
        track_a = make_long_bundle(stick_a)
        (root / 'suppressed').write_text(SUPPRESSED)
        env = dict(os.environ, TSAN_OPTIONS=f"suppressions={root / 'suppressed'}")

        for label, sflags, runner_prefix in sanitizers:
            print(f'=== {label} ===', flush=True)
            hist_bin = root / f'hist-{label}'
            subprocess.run([*cc, *base_flags, *sflags, '-Wl,--gc-sections', *(str(MODS / s) for s in HIST_SOURCES), '-lm', '-o', str(hist_bin)],
                           check=True)
            res = subprocess.run([*runner_prefix, str(hist_bin)], capture_output=True, text=True, check=True, env=env)
            print(res.stdout.strip(), flush=True)

            qa_bin = root / f'qa-{label}'
            subprocess.run([*cc, *base_flags, *sflags, '-Wl,--gc-sections', *(str(MODS / s) for s in QA_SOURCES), '-lm', '-o', str(qa_bin)],
                           check=True)
            res = subprocess.run(
                [*runner_prefix, str(qa_bin), str(root), str(track_a), str(stick_a), str(stick_b)],
                capture_output=True, text=True, timeout=300, env=env,
            )
            if res.returncode:
                print(res.stdout + res.stderr, file=sys.stderr)
                sys.exit(res.returncode)
            print(res.stdout.strip(), flush=True)
    print('PASS verify_carbon_integration_qa (ASan+UBSan and TSan)', flush=True)


if __name__ == '__main__':
    main()
