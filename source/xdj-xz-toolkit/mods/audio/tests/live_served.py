# SPDX-License-Identifier: MIT
"""The XZ side against the XZ Mods app's own live stems server, on loopback (Linux; run in WSL).

    python live_served.py HELPER --app <the app's xdj-xz-toolkit folder> [--cc gcc] [--sanitizer address|thread]

Needs numpy and soundfile in the Python that runs it (the app's worker makes FLAC pages with them). The pieces:
a stand-in unit that serves a synthetic stick (the app's own test stand-in), the app's server and worker from the
app's source tree with the worker's stand-in separator, the real xz-livestems helper, the real player half and
the stem engine (test_live_served.c). The deck plays the track the stick holds; the store it ends with must be
the stems in the server's cache, sample for sample."""
import argparse
import io
import os
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import numpy as np
import soundfile

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
ENGINE = ['overcue_file.c', 'stem_decode.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c', 'stem_mp3.c',
          'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']
LOOP = '127.0.0.1'
KEY = 17
CHUNK = 16384   # XZ_OC_FLAT_CHUNK


def track_audio(frames):
    rng = np.random.default_rng(11)
    tone = np.sin(np.arange(frames) * 2 * np.pi * 330 / 44100)[:, None] * 5000
    return np.clip(rng.normal(0, 2500, (frames, 2)) + tone, -32768, 32767).astype('<i2')


def stem_pcm(path):
    data = path.read_bytes()
    count, total = struct.unpack_from('>IQ', data, 12)
    out = []
    for index in range(count):
        offset, compressed, _expanded = struct.unpack_from('>QII', data, 24 + 48 * index)
        samples, rate = soundfile.read(io.BytesIO(data[offset:offset + compressed]), dtype='int16', always_2d=True)
        assert rate == 44100
        out.append(samples.astype('<i2'))
    pcm = np.concatenate(out)
    assert pcm.nbytes == total
    return pcm


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('helper', type=Path)
    p.add_argument('--app', type=Path, required=True)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--sanitizer', choices=['address', 'thread'])
    p.add_argument('--seconds', type=float, default=24.0)
    args = p.parse_args()
    sys.path.insert(0, str(args.app.resolve()))
    from builder import live_stems_proto as proto, live_stems_service as service
    from builder.jobs import Cancelled
    from builder.tests.live_stems_standins import StandInUnit, make_stick

    checks = ['-std=c11', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation']
    if args.sanitizer:
        checks += ['-fno-omit-frame-pointer', '-fno-sanitize-recover=all',
                   '-fsanitize=' + ('address,undefined' if args.sanitizer == 'address' else 'thread')]
    with tempfile.TemporaryDirectory(prefix='xz-live-served-') as folder:
        root = Path(folder)
        live_dir = Path(f'/dev/shm/xz-livestems-served-{os.getpid()}')
        shutil.rmtree(live_dir, ignore_errors=True)
        binary = root / 'live_served.exe'
        subprocess.run(shlex.split(args.cc) + checks + ['-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', f'-DXZ_LIVE_DIR="{live_dir}"']
                       + [str(AUDIO / name) for name in ENGINE]
                       + [str(AUDIO.parent / 'live_stems.c'), str(HERE / 'test_live_served.c'), '-pthread', '-lm', '-o', str(binary)], check=True)
        stick, data = root / 'stick', root / 'data'
        stick.mkdir()
        samples = track_audio(int(args.seconds * 44100))
        make_stick(stick, {KEY: ('Contents/Lab/track.wav', samples)})
        os.environ['XZ_BUILDER_DATA'] = str(data)
        unit = StandInUnit(stick)
        helper_port = 30000 + os.getpid() % 2000
        statuses, cancel = [], threading.Event()

        class Job:
            def check(self):
                if cancel.is_set():
                    raise Cancelled('Cancelled')

            def progress(self, stage, message, **details):
                if stage == 'live':
                    statuses.append(details['status'])

            def run(self, argv, **_options):
                raise AssertionError(f'no helper process is expected here: {argv}')

        worker = [sys.executable, str(args.app.resolve() / 'builder' / 'live_stems_worker.py'), '--fake', '--fake-delay', '0.02']
        server = service.Server({'units': [LOOP], 'preset': 'fast', 'unit_portmap_port': unit.portmap_port, 'unit_control_port': helper_port},
                                Job(), root / 'no-resources', worker_argv=worker, bind=LOOP)
        failure = []

        def serve():
            try:
                server.run()
            except Cancelled:
                pass
            except Exception as error:
                failure.append(error)

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        snapshot = root / 'store.s16'
        environment = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='print_stacktrace=1')
        environment.pop('XZ_MODS_LIVE_STEMS', None)
        try:
            subprocess.run([str(binary), 'served', str(stick / 'Contents/Lab/track.wav'), str(args.helper.resolve()), str(helper_port), str(KEY),
                            str(snapshot)], check=True, timeout=600, env=environment)
            deck = statuses[-1]['units'][0]['decks'][0]
            track = None
            for status in reversed(statuses):
                track = status['units'][0]['decks'][0]['track']
                if track:
                    break
            assert track and track['state'] == 'complete', track
            bundle = data / 'live-stems' / 'banks' / track['bundle']
            deadline = time.monotonic() + 10
            while not (bundle / 'complete.json').is_file() and time.monotonic() < deadline:
                time.sleep(0.1)
            stems = [stem_pcm(bundle / name) for name in proto.ROLE_FILES]
        except BaseException:
            log = live_dir / 'log'
            if log.exists():
                print('helper log (tail):\n' + '\n'.join(log.read_text(errors='replace').splitlines()[-25:]))
            print('server status (last):', statuses[-1] if statuses else None)
            raise
        finally:
            cancel.set()
            thread.join(timeout=20)
            unit.close()
            shutil.rmtree(live_dir, ignore_errors=True)
        if failure:
            raise failure[0]
        frames = len(samples)
        assert np.array_equal(stems[3], samples), 'the full mix the server sent is the track on the stick'
        assert np.array_equal(sum(stem.astype(np.int32) for stem in stems[:3]), samples.astype(np.int32)), 'the singles add up to the track'
        # The store as test_live_served.c wrote it: chunk after chunk, in each the three singles one after the other.
        expected = []
        for first in range(0, frames, CHUNK):
            for role in range(3):
                expected.append(stems[role][first:first + CHUNK])
        expected = np.concatenate(expected).reshape(-1)
        store = np.frombuffer(snapshot.read_bytes(), dtype='<i2')
        differ = int(np.count_nonzero(store != expected)) if store.shape == expected.shape else -1
        print(f'the deck\'s store against the stems in the app server\'s cache: {expected.size} samples, {differ} differ')
        assert differ == 0
        fetched = unit.read_bytes('track.wav')
        assert fetched == frames * 4 + 44, fetched
        print(f'PASS the XZ side against the app\'s server ({args.sanitizer or "no sanitizer"}): asked, fetched once from the unit '
              f'({fetched} bytes), {track["pages"]} pages separated and served, store bit for bit; the unit bound the stream: '
              f'{deck["bound"]}, {deck["in_ram"]} of {deck["needed"]} pages in RAM')


if __name__ == '__main__':
    main()
