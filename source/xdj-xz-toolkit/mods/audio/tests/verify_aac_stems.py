#!/usr/bin/env python3
"""Prepared stems of M4A tracks on decks 1 and 2, from a real M4A to the mixed samples.

    python3 mods/audio/tests/verify_aac_stems.py [--cc gcc] [--sanitizer address,undefined|thread|''] [--arm]

Encodes tracks with ffmpeg, decodes them with the desktop app's own helper (builder/audio_helper.c, built here) and makes
the sets from that, as the app does. Another set is made from ffmpeg's decode, which leaves the encoder's delay out, as
other tools' sets do. test_aac_stems.c then plays them through the real stream, store and readers. --arm runs the same
under qemu-arm, built for the player. A set's audio is noise, so one frame of error anywhere shows. Linux host.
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
from verify_extra_stems import bundle  # noqa: E402

SOURCES = [AUDIO / name for name in ('overcue_file.c', 'stem_decode.c', 'overcue_stream.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c',
                                     'stem_mp3.c', 'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c', 'tests/test_aac_stems.c')]
FLAGS = ['-std=c11', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-DMINIZ_NO_ARCHIVE_APIS',
         '-DMINIZ_NO_DEFLATE_APIS']
FFMPEG = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y']
# overcue_stream.c says so of its diagnostic counters; dr_flac's CPU probe writes the same constants from every thread.
SUPPRESSED = 'race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\n'


def run(command, **options):
    result = subprocess.run([str(c) for c in command], capture_output=True, timeout=600, **options)
    if result.returncode:
        raise SystemExit(f"FAILED ({result.returncode}): {' '.join(map(str, command))}\n"
                         f"{result.stdout[-2000:].decode(errors='replace')}{result.stderr[-4000:].decode(errors='replace')}")
    return result.stdout


def samples(raw):
    pcm = array.array('h')
    pcm.frombytes(raw)
    return pcm


def noise(seed, frames, shift=2):
    pcm = samples(random.Random(seed).randbytes(frames * 4))
    return array.array('h', (v >> shift for v in pcm))


def split(full):
    """Drums, harmonics and vocals that add up to the full mix, sample for sample."""
    harmonics = array.array('h', (v >> 2 for v in full))
    vocal = array.array('h', (v >> 2 for v in full[len(full) // 2 & ~1:] + full[:len(full) // 2 & ~1]))
    return array.array('h', (max(-32768, min(32767, f - h - v)) for f, h, v in zip(full, harmonics, vocal))), harmonics, vocal


def total(*parts):
    return array.array('h', (max(-32768, min(32767, sum(v))) for v in zip(*parts)))


def track(folder, helper, pcm, rate=44100, bitrate='256k', pns=0):
    """An M4A and its samples on the decks' timeline, by the desktop app's decoder."""
    path = folder / 'Contents/a/full.m4a'
    path.parent.mkdir(parents=True)
    run([*FFMPEG, '-f', 's16le', '-ar', rate, '-ac', 2, '-i', 'pipe:0', '-c:a', 'aac', '-b:a', bitrate, '-aac_pns', pns, '-map_metadata', '-1', path],
        input=pcm.tobytes())
    run([helper, 'convert', path, folder / 'decoded.wav'])
    decoded = (folder / 'decoded.wav').read_bytes()[44:]
    (folder / 'deck.s16').write_bytes(decoded)
    return path, samples(decoded)


def entry(folder, **changes):
    """The catalog entry as the desktop app writes it, with the source's size."""
    path = folder / 'CDJMODS/index.json'
    index = json.loads(path.read_text())
    index['tracks']['1'].update(changes)
    path.write_text(json.dumps(index))


def make(root, helper):
    """The cases: name -> arguments of test_aac_stems."""
    cases = {}

    def case(name, folder, mode, *arguments):
        cases[name] = [mode, folder / 'Contents/a/full.m4a', *arguments]
    # As the desktop app makes a set: from this decode, so at offset 0, found with one short look at two places.
    app = root / 'app'
    path, full = track(app, helper, noise(1, 44100 * 11))
    size = path.stat().st_size
    assert size >= 262144, 'a source this small is hashed at the open, never later'
    parts = split(full)
    bundle(app, parts, name='full.m4a')
    entry(app, source_size=size)
    (app / 'rest.s16').write_bytes(total(parts[0], parts[1]).tobytes())
    case('set of the desktop app', app, 'play', app / 'deck.s16', app / 'rest.s16', 0, 0, 'quick')
    # As another tool makes one: ffmpeg drops the encoder's 1024 frames, which the decks play.
    other = root / 'other'
    shutil.copytree(app / 'Contents', other / 'Contents')
    trimmed = samples(run([*FFMPEG, '-i', path, '-f', 's16le', '-ac', 2, 'pipe:1']))
    assert len(full) - len(trimmed) >= 2048
    parts = split(trimmed)
    bundle(other, parts, name='full.m4a')
    late = array.array('h', bytes(4096)) + total(parts[0], parts[1])
    (other / 'rest.s16').write_bytes((late.tobytes() + bytes(len(full) * 2))[:len(full) * 2])
    case('set of a trimming decoder', other, 'play', app / 'deck.s16', other / 'rest.s16', -1024000, 0, 'any')
    # A track that repeats every 512 frames (a held tone, a stuttered bar): the search finds an equal match at every
    # repeat and can settle on none. The set is the app's and as long as the track, so its start is the track's.
    loop = root / 'loop'
    path, full = track(loop, helper, noise(4, 512) * 900)
    parts = split(full)
    bundle(loop, parts, name='full.m4a')
    (loop / 'rest.s16').write_bytes(total(parts[0], parts[1]).tobytes())
    case('a loop as a track', loop, 'play', loop / 'deck.s16', loop / 'rest.s16', 0, 0, 'quick')
    # The same track with a trimmed set: two repeats early, it seems to fit at the start too. A set of another length
    # than the track is not taken at the track's start, however well it fits there.
    short = root / 'short'
    shutil.copytree(loop / 'Contents', short / 'Contents')
    bundle(short, split(full[2048:]), name='full.m4a')
    case('a loop as a track, trimmed set', short, 'never', loop / 'deck.s16')
    # 48 kHz: the set is at 44.1 kHz, as long as the app's resampling makes it.
    wide = root / 'wide'
    # Below 8 kHz: the stream reads another rate by linear interpolation, which full-band noise does not survive.
    soft = samples(run([*FFMPEG, '-f', 's16le', '-ar', 48000, '-ac', 2, '-i', 'pipe:0', '-af', 'lowpass=4000,lowpass=4000', '-f', 's16le', 'pipe:1'],
                       input=noise(3, 48000 * 9, 0).tobytes()))
    path, full = track(wide, helper, soft, rate=48000)
    count = -(-(len(full) // 2) * 44100 // 48000) * 2
    resampled = samples((run([*FFMPEG, '-i', wide / 'decoded.wav', '-ar', 44100, '-f', 's16le', 'pipe:1']) + bytes(8192))[:count * 2])
    bundle(wide, split(resampled), name='full.m4a')
    case('48 kHz', wide, 'play', wide / 'deck.s16', '-', 0, 60, 'quick')
    # Low bitrate with noise substitution, whose noise differs on every decoder: ffmpeg's stands in for the stock deck.
    low = root / 'low'
    tone = run([*FFMPEG, '-f', 'lavfi', '-i', 'aevalsrc=0.3*sin(440*t*(1+t/9))+0.05*random(0)|0.3*sin(557*t*(1+t/7))+0.05*random(1):s=44100:d=11',
                '-f', 's16le', 'pipe:1'])
    path, full = track(low, helper, samples(tone), bitrate='64k', pns=1)
    bundle(low, split(full), name='full.m4a')
    run([*FFMPEG, '-ignore_editlist', 1, '-i', path, '-map', '0:a:0', '-c', 'copy', '-f', 'adts', low / 'units.adts'])
    (low / 'deck.s16').write_bytes(run([*FFMPEG, '-i', low / 'units.adts', '-f', 's16le', 'pipe:1']))
    case('low bitrate, noise substitution', low, 'play', low / 'deck.s16', '-', 0, 50, 'any')
    # The file is another one: by its size at the open, by its hash once the stems play.
    grown = root / 'grown'
    shutil.copytree(app, grown)
    entry(grown, source_size=size + 1)
    case('another size', grown, 'refuse')
    changed = root / 'changed'
    shutil.copytree(app, changed)
    data = bytearray((changed / 'Contents/a/full.m4a').read_bytes())
    brand = data.index(b'ftypM4A ') + 8
    data[brand + 4] ^= 1  # a minor version: the same audio in another file
    (changed / 'Contents/a/full.m4a').write_bytes(data)
    case('another file of the same size', changed, 'changed', app / 'deck.s16')
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    parser.add_argument('--sanitizer', default='address,undefined', help="'' for none")
    parser.add_argument('--arm', action='store_true')
    parser.add_argument('--arm-cc', default='arm-linux-gnueabi-gcc')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--only', help='a part of a case name')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-aac-stems-') as name:
        root = Path(name)
        builds = {}
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            helper = pool.submit(run, [*shlex.split(args.cc), '-O2', '-ffp-contract=off', MODS.parent / 'builder/audio_helper.c', '-I', AUDIO / 'vendor/dr_libs', '-lm', '-o', root / 'helper'])
            sanitize = [f'-fsanitize={args.sanitizer}', '-fno-sanitize-recover=all'] if args.sanitizer else []
            builds[args.sanitizer or 'plain'] = [], pool.submit(run, [*shlex.split(args.cc), *FLAGS, '-O1', *sanitize, *SOURCES, '-pthread', '-lm', '-o', root / 'host'])
            if args.arm:
                builds['ARM, qemu'] = ['qemu-arm', '-cpu', 'cortex-a9'], pool.submit(run, [args.arm_cc, '-static', *FLAGS, '-O2', '-mcpu=cortex-a9',
                    '-marm', '-mfloat-abi=softfp', '-mfpu=neon', *SOURCES, '-pthread', '-lm', '-o', root / 'arm'])
            helper.result()
            cases = make(root / 'usb', root / 'helper')
            (root / 'suppressed').write_text(SUPPRESSED)
            environment = dict(os.environ, TSAN_OPTIONS=f"suppressions={root / 'suppressed'}")
            jobs = []
            for (build, (wrap, built)), binary in zip(builds.items(), ('host', 'arm')):
                built.result()
                jobs += [(f'{title} ({build})', pool.submit(run, [*wrap, root / binary, *arguments], env=environment))
                         for title, arguments in cases.items() if not args.only or args.only in title]
            for title, job in jobs:
                print(f'--- {title}\n{job.result().decode().rstrip()}', flush=True)
    print('PASS prepared stems of M4A tracks on decks 1 and 2')


if __name__ == '__main__':
    main()
