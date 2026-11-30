"""Live stems in the stem engine: a store filled from a live source against the same stems from files.

Builds test_live_store.c (the stream engine with a live source over fixture stem files) and runs it on zlib
pages at 96 kHz, FLAC pages at 96 kHz, an MP3-style timeline shift, and FLAC pages at 44.1 kHz, where the store
is a plain copy and is compared with the files' own PCM. With --chain (Linux, a built helper) it also runs the
whole chain: a provider on loopback, the real xz-livestems helper, the shared file and the player half."""
import argparse
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
from verify_overcue import fixture, four_file  # noqa: E402
from flac_fixture import repack  # noqa: E402

ENGINE = ['overcue_file.c', 'stem_decode.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c', 'stem_mp3.c',
          'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']


def main():
    p = argparse.ArgumentParser(description=__doc__)
    compiler = p.add_mutually_exclusive_group(required=True)
    compiler.add_argument('--zig')
    compiler.add_argument('--cc')
    p.add_argument('--sanitizer', choices=['address', 'thread'])
    p.add_argument('--chain', type=Path, help='the xz-livestems helper built for this host: also run the whole chain')
    p.add_argument('--libsndfile-fixture', type=Path,
                   help='a fixture from make_libsndfile_fixture.py: 44.1 kHz FLAC pages as the XZ Mods app encodes them')
    args = p.parse_args()
    compiler = [str(Path(args.zig).resolve()), 'cc'] if args.zig else shlex.split(args.cc)
    checks = ['-std=c11', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation']
    if args.sanitizer:
        checks += ['-fno-omit-frame-pointer', '-fno-sanitize-recover=all',
                   '-fsanitize=' + ('address,undefined' if args.sanitizer == 'address' else 'thread')]
    environment = dict(os.environ)
    environment.pop('XZ_MODS_LIVE_STEMS', None)
    with tempfile.TemporaryDirectory(prefix='xz-live-stems-') as folder:
        root = Path(folder)
        binary = root / 'live_store.exe'
        subprocess.run(compiler + checks + ['-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS']
                       + [str(ROOT / name) for name in ENGINE]
                       + [str(HERE / 'test_live_store.c'), '-pthread', '-lm', '-o', str(binary)], check=True)

        def run(*arguments, timeout=240):
            subprocess.run([str(binary), *map(str, arguments)], check=True, timeout=timeout, env=environment)

        # The way toward usable stems as PLAY draws it (live_progress.h): stages, a bar that never goes down, time
        # left only from a steady measured rate.
        progress = root / 'live_progress.exe'
        subprocess.run(compiler + checks + [str(HERE / 'test_live_progress.c'), '-o', str(progress)], check=True)
        subprocess.run([str(progress)], check=True, timeout=120, env=environment)
        # Which deck's store the stems server feeds first (live_priority.h): the deck playing on air, then the
        # playing one, then a paused one; held decks build nothing until the first is 30 s ahead (2026-11-28).
        priority = root / 'live_priority.exe'
        subprocess.run(compiler + checks + [str(HERE / 'test_live_priority.c'), '-o', str(priority)], check=True)
        subprocess.run([str(priority)], check=True, timeout=60, env=environment)

        source, bundle, _, _ = fixture(root / 'zlib-usb', signal=True)
        run('store', source)
        # A deck cued and paused: lined up from the track file, the whole store built before PLAY (2026-11-27).
        run('paused', source, timeout=600)
        run('over', source)
        # An MP3 Info frame plus encoder and decoder delay, as a provider's timeline may differ from the deck's.
        run('store', source, '2257.4')
        repack(source, bundle)        # FLAC pages at 96 kHz
        four_file(source, bundle)
        run('store', source)
        source44, bundle44, _, _ = fixture(root / 'flac44-usb', signal=True)
        repack(source44, bundle44, rate=44100)
        run('direct', source44, '29')
        run('store', source44)        # 44.1 kHz stems with a fractional lag: resampled, still equal to the store from files
        run('paused', source44, timeout=600)
        sndfile = None
        if args.libsndfile_fixture:
            # The same two with pages from libsndfile's encoder, the one the app's live stems server uses.
            sndfile = args.libsndfile_fixture.resolve() / 'Contents' / 'artist' / 'track.mp3'
            run('direct', sndfile, '29')
            run('store', sndfile)
        if args.chain:
            # The whole chain on loopback: provider, helper, shared file, player half, stream, store. Once with
            # zlib pages at 96 kHz as OverCue serves them, once with FLAC pages at 44.1 kHz.
            import live_chain
            engine = [str(ROOT / name) for name in ENGINE]
            source96, bundle96, _, _ = fixture(root / 'chain96-usb', signal=True)
            live_chain.run(args.chain.resolve(), compiler, checks, engine, ROOT.parent / 'live_stems.c', source96, bundle96,
                           root, environment, 'zlib96')
            live_chain.run(args.chain.resolve(), compiler, checks, engine, ROOT.parent / 'live_stems.c', source44, bundle44,
                           root, environment, 'flac44')
            if sndfile:
                live_chain.run(args.chain.resolve(), compiler, checks, engine, ROOT.parent / 'live_stems.c', sndfile,
                               sndfile.parents[2] / 'CDJMODS' / 'stems' / '0123456789abcdef', root, environment, 'libsndfile44')
    print('PASS live stems in the stem engine' + (' and through the whole chain' if args.chain else ''))


if __name__ == '__main__':
    main()
