#!/usr/bin/env python3
"""Raw four-stem sets (audio/RAW4.md) from real track files to the mixed samples, on decks 1/2 and 3/4.

    python3 mods/audio/tests/verify_raw4.py [--cc gcc] [--sanitizer address,undefined|thread|''] [--arm] [--only PART]

Encodes one piece of noise as FLAC, WAV, AIFF, MP3 and AAC (M4A), decodes each with the desktop app's own helper
(builder/audio_helper.c, built here) and makes the sets from that, as the app does. test_raw4.c then plays them through the
real loader, stream, store and mixer. Noise, so one frame of error anywhere shows. OverCue sets stand beside them: they
must open and play as before. --arm runs the same under qemu-arm, built for the player with NEON. Linux host, FFmpeg.
"""
import argparse
import array
import concurrent.futures
import json
import os
from pathlib import Path
import random
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
AUDIO, MODS = HERE.parent, HERE.parents[1]
sys.path[:0] = [str(HERE), str(MODS / 'tests')]
import raw4_fixture as raw4  # noqa: E402
from verify_extra_stems import bundle as overcue_bundle, write_wav  # noqa: E402

SOURCES = [AUDIO / name for name in ('overcue_file.c', 'stem_decode.c', 'overcue_stream.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c',
                                     'stem_mp3.c', 'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c', 'tests/test_raw4.c')]
FLAGS = ['-std=c11', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-DMINIZ_NO_ARCHIVE_APIS',
         '-DMINIZ_NO_DEFLATE_APIS']
FFMPEG = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y']
SUPPRESSED = 'race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n'  # verify_aac_stems.py says why
INFO_FRAME = 1152  # the stock player plays an MP3's info frame as silence; stem_media.c counts it on decks 3/4 too


def run(command, **options):
    result = subprocess.run([str(c) for c in command], capture_output=True, timeout=1200, **options)
    if result.returncode:
        raise SystemExit(f"FAILED ({result.returncode}): {' '.join(map(str, command))}\n"
                         f"{result.stdout[-3000:].decode(errors='replace')}{result.stderr[-4000:].decode(errors='replace')}")
    return result.stdout


def samples(raw):
    pcm = array.array('h')
    pcm.frombytes(raw)
    return pcm


def noise(seed, frames, shift=1):
    return array.array('h', (v >> shift for v in samples(random.Random(seed).randbytes(frames * 4))))


def encode(root, name, pcm, *codec, rate=44100):
    path = root / 'Contents/a' / name
    path.parent.mkdir(parents=True, exist_ok=True)
    run([*FFMPEG, '-f', 's16le', '-ar', rate, '-ac', 2, '-i', 'pipe:0', '-map_metadata', '-1', *codec, path], input=pcm.tobytes())
    return path


def decode(helper, path, root):
    run([helper, 'convert', path, root / 'decoded.wav'])
    return samples((root / 'decoded.wav').read_bytes()[44:])


def write(root, deck, stems, mix):
    (root / 'deck.s16').write_bytes(deck.tobytes())
    (root / 'mix.s16').write_bytes(mix.tobytes())
    for name, pcm in stems.items():
        (root / f'{name}.s16').write_bytes(pcm.tobytes())


def make(root, helper):
    """name -> (arguments of test_raw4, environment)."""
    cases = {}

    def case(name, *arguments, **environment):
        cases[name] = arguments, environment
    pcm = noise(1, 44100 * 14)
    formats = {
        'FLAC': ('full.flac', ['-c:a', 'flac']),
        'WAV': ('full.wav', ['-c:a', 'pcm_s16le']),
        'AIFF': ('full.aiff', ['-c:a', 'pcm_s16be']),
        'AAC-LC M4A': ('full.m4a', ['-c:a', 'aac', '-b:a', '256k', '-aac_pns', '0']),
        'MP3': ('full.mp3', ['-c:a', 'libmp3lame', '-b:a', '320k', '-write_xing', '0', '-id3v2_version', '0']),
        'MP3 with a LAME tag': ('full.mp3', ['-c:a', 'libmp3lame', '-b:a', '320k']),
    }
    for title, (name, codec) in formats.items():
        folder = root / title.replace(' ', '-')
        source = encode(folder, name, pcm, *codec)
        mix = decode(helper, source, folder)
        shift = INFO_FRAME if title == 'MP3 with a LAME tag' else 0
        stems = raw4.split(mix)
        raw4.bundle(folder, stems, name=name)
        write(folder, array.array('h', bytes(shift * 4)) + mix, stems, mix)
        case(f'{title}: the files', 'sum', source, folder / 'mix.s16')
        for deck in ('deck12', 'deck34'):
            case(f'{title}: {deck}', 'play', source, folder / 'deck.s16', folder, shift, deck)
    # Another rate, and 24 bits: the set is 44.1 kHz and 16 bits. Below 8 kHz, as in verify_aac_stems.py: lining up reads
    # another rate by linear interpolation, which full-band noise does not survive.
    for title, rate, codec, least in (('48 kHz FLAC', 48000, 'flac', 60), ('96 kHz WAV', 96000, 'pcm_s16le', 60)):
        folder = root / title.replace(' ', '-')
        soft = samples(run([*FFMPEG, '-f', 's16le', '-ar', rate, '-ac', 2, '-i', 'pipe:0', '-af', 'lowpass=4000,lowpass=4000', '-f', 's16le', 'pipe:1'],
                           input=noise(3, rate * 9, 0).tobytes()))
        source = encode(folder, 'full.' + ('flac' if codec == 'flac' else 'wav'), soft, '-c:a', codec, rate=rate)
        full = decode(helper, source, folder)
        count = -(-(len(full) // 2) * 44100 // rate) * 2
        mix = samples((run([*FFMPEG, '-i', folder / 'decoded.wav', '-ar', 44100, '-f', 's16le', 'pipe:1']) + bytes(8192))[:count * 2])
        raw4.bundle(folder, raw4.split(mix), name=source.name)
        (folder / 'deck.s16').write_bytes(full.tobytes())
        for deck in ('deck12', 'deck34'):
            case(f'{title}: {deck}', 'near', source, folder / 'deck.s16', least, deck)
    # Beside OverCue sets.
    short = noise(5, 44100 * 5, 3)
    three = [short, noise(6, 44100 * 5, 3), noise(7, 44100 * 5, 3)]
    both = root / 'both'
    overcue_bundle(both, three)
    full = both / 'Contents/a/full.wav'
    overcue_only = root / 'overcue'
    shutil.copytree(both, overcue_only)
    case('an OverCue set alone', 'prefer', overcue_only / 'Contents/a/full.wav', 'three')
    mix = samples(full.read_bytes()[44:])
    raw4.bundle(both, raw4.split(mix))
    case('both kinds of set', 'prefer', full, 'four')
    damaged = root / 'damaged'
    shutil.copytree(both, damaged)
    file = damaged / 'XZ_STEMS/00112233445566aa/stem-bass.s16le.pgz'
    file.write_bytes(file.read_bytes()[:-9])
    case('a damaged four-stem set beside an OverCue set', 'prefer', damaged / 'Contents/a/full.wav', 'three')
    alone = root / 'alone'
    shutil.copytree(damaged, alone)
    shutil.rmtree(alone / 'CDJMODS')
    case('a damaged four-stem set alone', 'refuse', alone / 'Contents/a/full.wav', 'Four-stem set is missing or invalid')

    def copy(name, **changes):
        folder = root / name
        shutil.copytree(both, folder)
        shutil.rmtree(folder / 'CDJMODS')
        path = folder / 'XZ_STEMS/index.json'
        index = json.loads(path.read_text())
        index['tracks']['1'].update(changes)
        path.write_text(json.dumps(index))
        return folder / 'Contents/a/full.wav', index, path
    size = full.stat().st_size
    case('found by its content', 'prefer', copy('moved', file_path='/Contents/a/elsewhere.wav')[0], 'four', 'moved')
    case('another size', 'refuse', copy('size', source_size=size + 1)[0], 'do not match this source file')
    case('another file', 'refuse', copy('hash', source_sha256='0' * 64)[0], 'do not match this source file')
    case('a rate its pages do not have', 'refuse', copy('rate', sample_rate=96000)[0], 'missing or invalid')
    source, index, path = copy('schema')
    path.write_text(json.dumps({**index, 'schema': 'overcue-index/1'}))
    case('a catalog of another schema', 'prefer', source, 'none')
    source, index, path = copy('swapped')  # a four-stem catalog where OverCue's belongs is not read as one
    (path.parents[1] / 'CDJMODS').mkdir()
    shutil.move(path, path.parents[1] / 'CDJMODS/index.json')
    case('a four-stem catalog in CDJMODS', 'prefer', source, 'none')
    # A catalog and its files that do not belong together.
    wrong = 'missing or invalid'
    case('frames of a longer track', 'refuse', copy('longer', frames=44100 * 5 + 1)[0], wrong)
    case('frames of several hours', 'refuse', copy('hours', frames=44100 * 3600 * 5)[0], wrong)
    case('frames that are none', 'refuse', copy('none', frames=0)[0], wrong)
    source = copy('one-gone')[0]
    (source.parents[2] / 'XZ_STEMS/00112233445566aa/stem-inst.s16le.pgz').unlink()
    case('one of the four stems is gone', 'refuse', source, wrong)
    source = copy('swapped-stems')[0]
    stem = source.parents[2] / 'XZ_STEMS/00112233445566aa'
    shutil.copy(stem / 'stem-drums.s16le.pgz', stem / 'stem-bass.s16le.pgz')
    case('one stem twice', 'refuse', source, wrong)
    case('a bundle that is not on the stick', 'refuse', copy('no-bundle', bundle='ffffffffffffffff')[0], wrong)
    source, index, path = copy('cut-catalog')
    path.write_text(json.dumps(index)[:-40])
    case('a catalog cut short', 'prefer', source, 'none')
    beside = root / 'beside'  # the four-stem set's folder was deleted, its entry was not
    shutil.copytree(both, beside)
    shutil.rmtree(beside / 'XZ_STEMS/00112233445566aa')
    case('a four-stem set without its folder beside an OverCue set', 'prefer', beside / 'Contents/a/full.wav', 'three')
    # Longer than the store: 100 s in a pool of 8 segments, and four decks of 150 s in the unit's 56.
    for title, seconds, mode, pool in (('rolling window', 100, 'bubble', '8'), ('four decks at once', 150, 'decks', '')):
        folder = root / mode
        second = noise(8, 44100 * 10)
        long = array.array('h')
        for turn in range(seconds // 10):  # each ten seconds unlike the others, cheaply
            long.extend(second[turn * 2 * 977:] + second[:turn * 2 * 977])
        path = folder / 'Contents/a/full.wav'
        write_wav(path, long)
        stems = raw4.split(long)
        raw4.bundle(folder, stems)
        write(folder, long, stems, long)
        case(title, mode, path, folder / 'deck.s16', folder, **({'XZ_MODS_STEM_POOL_EXTENTS': pool} if pool else {}))
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--sanitizer', default='address,undefined', help="'' for none")
    parser.add_argument('--arm', action='store_true')
    parser.add_argument('--arm-cc', default='arm-linux-gnueabi-gcc')
    parser.add_argument('--no-host', action='store_true', help='with --arm: the ARM build only')
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--only', help='a part of a case name')
    parser.add_argument('--fixtures', type=Path, help='keep the generated tracks and sets here, and use them again')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-raw4-') as name:
        root = Path(name)
        builds = {}
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            helper = pool.submit(run, [*shlex.split(args.cc), '-O2', '-ffp-contract=off', MODS.parent / 'builder/audio_helper.c', '-I', AUDIO / 'vendor/dr_libs', '-lm', '-o', root / 'helper'])
            if not args.no_host:
                sanitize = [f'-fsanitize={args.sanitizer}', '-fno-sanitize-recover=all'] if args.sanitizer else []
                builds[args.sanitizer or 'plain', root / 'host'] = [], pool.submit(run, [*shlex.split(args.cc), *FLAGS, '-O1', *sanitize, *SOURCES, '-pthread', '-lm', '-o', root / 'host'])
            if args.arm:
                builds['ARM, qemu', root / 'arm'] = ['qemu-arm', '-cpu', 'cortex-a9'], pool.submit(run, [args.arm_cc, '-static', *FLAGS, '-O2', '-mcpu=cortex-a9',
                    '-marm', '-mfloat-abi=softfp', '-mfpu=neon', *SOURCES, '-pthread', '-lm', '-o', root / 'arm'])
            helper.result()
            tracks = args.fixtures or root / 'usb'
            kept = tracks / 'cases.json'
            if not kept.exists():
                kept.parent.mkdir(parents=True, exist_ok=True)
                kept.write_text(json.dumps(make(tracks, root / 'helper'), default=str))
            cases = json.loads(kept.read_text())
            (root / 'suppressed').write_text(SUPPRESSED)
            environment = dict(os.environ, TSAN_OPTIONS=f"suppressions={root / 'suppressed'}")
            jobs = []
            for (build, binary), (wrap, built) in builds.items():
                built.result()
                # The two long ones measure whether the worker keeps up with real time: each by itself, and not under an emulator.
                timed = ('rolling window', 'four decks at once')
                chosen = {title: item for title, item in cases.items() if not args.only or args.only in title}
                jobs += [(f'{title} ({build})', pool.submit(run, [*wrap, binary, *arguments], env={**environment, **extra}))
                         for title, (arguments, extra) in chosen.items() if title not in timed]
                for title, job in jobs:
                    print(f'--- {title}\n{job.result().decode().rstrip()}', flush=True)
                jobs = []
                for title in timed:
                    if title in chosen and not wrap:
                        arguments, extra = chosen[title]
                        print(f'--- {title} ({build})\n{run([binary, *arguments], env={**environment, **extra}).decode().rstrip()}', flush=True)
    print('PASS raw four-stem sets')


if __name__ == '__main__':
    main()
