"""DECK 3/4 stems: the real player, stem engine, stream, store and readers over a prepared set made here.

    python3 mods/tests/verify_extra_stems.py [--cc gcc]

Builds tests/test_extra_stems.c three ways, side by side: AddressSanitizer + UndefinedBehaviorSanitizer,
ThreadSanitizer (the threaded part), and a plain build whose allocator, mutex, file and sleep calls are wrapped, so a
deck worker inside the stem code is caught making one. The M4A's set is made from the decode of the desktop app's own
helper (builder/audio_helper.c, built here). Needs ffmpeg (the 44.1 kHz FLAC pages) and a Linux host.
"""
import argparse
import array
import hashlib
import json
import os
import random
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODS = HERE.parent
sys.path.insert(0, str(MODS / 'audio/tests'))
from flac_fixture import repack  # noqa: E402
import raw4_fixture  # noqa: E402

FRAMES = 44100 * 14
LONG = 44100 * 50   # five store segments: with a three-segment pool the store is a bubble around the playhead
SOURCES = ['extra_player.c', 'extra_stems.c', 'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c', 'anlz_extra.c',
           'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'audio/overcue_file.c', 'audio/stem_decode.c',
           'audio/overcue_stream.c', 'audio/stem_pool.c', 'audio/foreign_stems.c', 'audio/stem_media.c', 'audio/stem_mp3.c',
           'audio/vendor/miniz/miniz_tinfl.c', 'audio/vendor/sha256/sha256.c', 'tests/test_extra_stems.c']
# Known and harmless, in code decks 1 and 2 share: xz_oc_stream_diag copies the worker's plain diagnostic counters
# (overcue_stream.c says so), and dr_flac's CPU probe writes the same constants from every thread that opens a page.
SUPPRESSED = 'race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n'
WRAPPED = ['malloc', 'calloc', 'realloc', 'free', 'pthread_mutex_lock', 'pthread_mutex_trylock', 'fread', 'fopen', 'nanosleep', 'fseeko']


def add(*parts):
    return array.array('h', (sum(v) for v in zip(*parts)))


def write_wav(path, pcm):
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2), w.setsampwidth(2), w.setframerate(44100), w.writeframes(pcm.tobytes())


def bundle(root, parts, lead=0, name='full.wav'):
    """A four-file 44.1 kHz FLAC set for root/Contents/a/<name>, starting lead frames late."""
    source = root / 'Contents/a' / name
    if name.endswith('.wav'):
        write_wav(source, add(*parts))
    folder = root / 'CDJMODS/stems/0123456789abcdef'
    folder.mkdir(parents=True)
    silence = array.array('h', bytes(lead * 4))
    roles = {}
    for role, pcm in (('drums', parts[0]), ('harmonics', parts[1]), ('vocal', parts[2]), ('full-mix', add(*parts))):
        raw = (silence + pcm).tobytes()
        pages = [raw[i:i + 131072] for i in range(0, len(raw), 131072)]
        packed = [zlib.compress(page, 0) for page in pages]
        offset = 24 + 48 * len(pages)
        table = b'OVPGZ001' + struct.pack('>IIQ', 131072, len(pages), len(raw))
        for page, part in zip(pages, packed):
            table += struct.pack('>QII', offset, len(part), len(page)) + hashlib.sha256(page).digest()
            offset += len(part)
        (folder / f'stems-sidecar-{role}.s16le.pgz').write_bytes(table + b''.join(packed))
        roles[role] = {'loudness_gain': 1, 'bytes': len(raw), 'page_table_sha256': hashlib.sha256(table).hexdigest()}
    (root / 'CDJMODS/index.json').write_text(json.dumps({'schema': 'overcue-index/1', 'tracks': {
        '1': {'file_path': '/Contents/a/' + name, 'bundle': folder.name}}}))
    (folder / 'overcue-manifest.json').write_text(json.dumps({
        'schema': 'overcue-stems/4', 'runtime': {'sample_rate': 96000, 'channels': 2, 'format': 's16le', 'frames': len(raw) // 4},
        'source': {'sha256': hashlib.sha256(source.read_bytes()).hexdigest()}, 'roles': roles}))
    repack(source, folder, rate=44100)
    return folder


MADE = '5'


def make(folder, helper):
    folder.mkdir(parents=True, exist_ok=True)
    rng = random.Random(34)
    parts = []
    for r in range(3):
        noise = array.array('h')
        noise.frombytes(rng.randbytes(FRAMES * 4))
        parts.append(array.array('h', (v >> 3 for v in noise)))
        (folder / f'part{r}.s16').write_bytes(parts[r].tobytes())
    bundle(folder / 'one', parts)
    write_wav(folder / 'one/Contents/a/novox.wav', add(parts[0], parts[1]))
    bundle(folder / 'late', parts, lead=29)
    broken = bundle(folder / 'bad', parts) / 'stems-sidecar-vocal.s16le.pgz'
    data = bytearray(broken.read_bytes())
    data[40] ^= 255
    broken.write_bytes(data)
    # An MP3 with an info frame, and a set made from its decode as OverCue makes one. The deck counts the info frame's
    # 1152 frames in front, as the stock player does (audio/stem_media.c); the set does not.
    mp3 = folder / 'mp3/Contents/a/full.mp3'
    mp3.parent.mkdir(parents=True)
    ffmpeg = ['ffmpeg', '-hide_banner', '-loglevel', 'error']
    subprocess.run([*ffmpeg, '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', 'pipe:0', '-c:a', 'libmp3lame', '-b:a', '320k', str(mp3)],
                   input=add(*parts).tobytes(), check=True)
    full = array.array('h')
    full.frombytes(subprocess.run([*ffmpeg, '-i', str(mp3), '-f', 's16le', '-ar', '44100', '-ac', '2', 'pipe:1'],
                                  capture_output=True, check=True).stdout)
    count = len(full)
    harmonics, vocal = (array.array('h', (v >> 2 for v in (part + part)[:count])) for part in parts[1:])
    drums = array.array('h', (max(-32768, min(32767, f - h - v)) for f, h, v in zip(full, harmonics, vocal)))
    bundle(folder / 'mp3', (drums, harmonics, vocal), name='full.mp3')
    (folder / 'mp3/vocal.s16').write_bytes(vocal.tobytes())
    # An M4A, and a set made from the desktop app's decode of it: the encoder's delay stays in, as on every deck.
    # aactrim has one made from ffmpeg's decode, which leaves those 1024 frames out.
    m4a = folder / 'aac/Contents/a/full.m4a'
    m4a.parent.mkdir(parents=True)
    subprocess.run([*ffmpeg, '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', 'pipe:0', '-c:a', 'aac', '-b:a', '256k', '-aac_pns', '0', str(m4a)],
                   input=add(*parts).tobytes(), check=True)
    subprocess.run([str(helper), 'convert', str(m4a), str(folder / 'aac.wav')], check=True, capture_output=True)
    full = array.array('h')
    full.frombytes((folder / 'aac.wav').read_bytes()[44:])
    for name, delay in (('aac', 0), ('aactrim', 2048)):
        harmonics, vocal = (array.array('h', (v >> 1 for v in (part + part)[:len(full) - delay])) for part in parts[1:])
        drums = array.array('h', (max(-32768, min(32767, f - h - v)) for f, h, v in zip(full[delay:], harmonics, vocal)))
        target = folder / name / 'Contents/a/full.m4a'
        if not target.exists():
            target.parent.mkdir(parents=True)
            shutil.copyfile(m4a, target)
        bundle(folder / name, (drums, harmonics, vocal), name='full.m4a')
        if not delay:
            write_wav(m4a.with_name('novox.wav'), add(drums, harmonics))
            for r, pcm in enumerate((drums, harmonics, vocal, full)):
                (folder / f'aac/part{r}.s16').write_bytes(pcm.tobytes())
    bar = array.array('h')
    bar.frombytes(rng.randbytes(512 * 4))
    loop = folder / 'aacloop/Contents/a/full.m4a'
    loop.parent.mkdir(parents=True)
    subprocess.run([*ffmpeg, '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', 'pipe:0', '-c:a', 'aac', '-b:a', '256k', '-aac_pns', '0', str(loop)],
                   input=array.array('h', (v >> 2 for v in bar * 1000)).tobytes(), check=True)
    subprocess.run([str(helper), 'convert', str(loop), str(folder / 'aacloop.wav')], check=True, capture_output=True)
    full = array.array('h')
    full.frombytes((folder / 'aacloop.wav').read_bytes()[44:])
    third = array.array('h', (v // 3 for v in full))
    bundle(folder / 'aacloop', (array.array('h', (f - 2 * t for f, t in zip(full, third))), third, third), name='full.m4a')
    # A track longer than the store may hold (the test lowers the pool), and the same without its vocals.
    long = []
    for r in range(3):
        noise = array.array('h')
        noise.frombytes(rng.randbytes(LONG * 4))
        long.append(array.array('h', (v >> 3 for v in noise)))
        (folder / 'long').mkdir(exist_ok=True)
        (folder / f'long/part{r}.s16').write_bytes(long[r].tobytes())
    bundle(folder / 'long', long)
    write_wav(folder / 'long/Contents/a/novox.wav', add(long[0], long[1]))
    # A four-stem set (audio/RAW4.md), and the track without its vocals and without its bass.
    full = add(*parts)
    write_wav(folder / 'raw/Contents/a/full.wav', full)
    four = raw4_fixture.split(full)
    raw4_fixture.bundle(folder / 'raw', four)
    for out, name in (('vocal', 'novox'), ('bass', 'nobass')):
        write_wav(folder / f'raw/Contents/a/{name}.wav', add(*(pcm for stem, pcm in four.items() if stem != out)))
    (folder / 'made').write_text(MADE)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default='gcc')
    parser.add_argument('--fixtures', type=Path, help='keep the generated tracks and sets here, and use them again')
    args = parser.parse_args()
    flags = ['-std=c11', '-g', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
             '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', '-DXZ_OC_FLAT_FLOOR=3', '-I' + str(MODS), '-I' + str(MODS / 'audio'), '-pthread']
    builds = {
        'AddressSanitizer + UndefinedBehaviorSanitizer': (['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], []),
        'ThreadSanitizer': (['-fsanitize=thread'], ['threads']),
        'wrapped calls': (['-O2', '-DXZ_WRAP', '-Wl,' + ','.join('--wrap=' + name for name in WRAPPED)], []),
    }
    with tempfile.TemporaryDirectory(prefix='xz-extra-stems-') as folder:
        folder = Path(folder)
        tracks = args.fixtures or folder
        if (tracks / 'made').exists() and (tracks / 'made').read_text() != MADE:
            sys.exit(f'{tracks} holds the fixtures of another version of this test: give an empty folder')
        if not (tracks / 'made').exists():
            helper = folder / 'helper'
            subprocess.run([*shlex.split(args.cc), '-O2', '-ffp-contract=off', str(MODS.parent / 'builder/audio_helper.c'), '-I', str(MODS / 'audio/vendor/dr_libs'), '-lm',
                            '-o', str(helper)], check=True)
            make(tracks, helper)

        (folder / 'suppressed').write_text(SUPPRESSED)
        environment = dict(os.environ, TSAN_OPTIONS=f"suppressions={folder / 'suppressed'}")

        def one(item):
            number, (name, (extra, arguments)) = item
            binary = folder / f'test{number}'
            built = subprocess.run([*shlex.split(args.cc), *flags, *extra, *(str(MODS / s) for s in SOURCES), '-lm', '-o', str(binary)],
                                   capture_output=True, text=True)
            if built.returncode:
                return name, built.returncode, built.stderr
            ran = subprocess.run([str(binary), str(tracks), *arguments], capture_output=True, text=True, timeout=600, env=environment)
            return name, ran.returncode, ran.stdout + ran.stderr
        with ThreadPoolExecutor(3) as pool:
            results = list(pool.map(one, enumerate(builds.items())))
    for name, code, text in results:
        print(f'--- {name}\n{text.strip()}')
        if code:
            sys.exit(f'FAIL {name}: exit {code}')
        print(f'PASS {name}')


if __name__ == '__main__':
    main()
