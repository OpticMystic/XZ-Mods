# SPDX-License-Identifier: MIT
"""Live stems worker: separates tracks chunk by chunk in playing order and writes paged stem files that fill
while a deck reads them.

Run under the managed Python, beside inference.py: ``python -I live_stems_worker.py --preset fast ...``. It uses
the separators, the registry and the chunk, hop and window of inference.py, so a finished track holds the same
estimates as the app's offline separation of that track; only the order of the work differs. Nothing is
installed, downloaded or sent anywhere.

Requests on stdin, one JSON object per line:
  {"op":"open","id":N,"input":WAV,"out":FOLDER,"frame":F}   44.1 kHz 16-bit stereo WAV; work starts at frame F
  {"op":"seek","id":N,"frame":F}                             carry on from frame F (a jump on the deck)
  {"op":"close","id":N}                                      stop work on that track
  {"op":"warm"}                                              load the separators now, before any track
  {"op":"quit"}
Events on stdout, one JSON object per line:
  ready      {"device"}
  warm       {"seconds","device"}            the separators are loaded
  opened     {"id","frames","pages","codec":4,"sample_rate":44100}
  pages      {"id","role","pages":[...]}     table entries of these pages are in the file, their data before them
  progress   {"id","built","pages","seconds","speed"}   speed: seconds of audio separated per second
  done       {"id","seconds","speed","device"}
  failed     {"id"?, "error"}
  closed     {"id"}

Files in FOLDER: stems-sidecar-{drums,harmonics,vocal,full-mix}.s16le.pgz, container OVPGZ004 (FLAC pages of
131,072 bytes of 16-bit stereo at 44.1 kHz): header, a page table whose entries are zero until their page is
there, then the pages in the order they were made. Stems are at the level of the track: the three singles add up
to the full mix sample for sample (a single that would exceed full scale is clipped). The full mix is the
decoded track itself and is written first, whole: a deck needs it to find its place in the stems.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
import os
import queue
import struct
import sys
import threading
import time
import wave
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:  # -I leaves the script's folder off the path
    sys.path.insert(0, str(HERE))

RATE = 44100
PAGE_BYTES = 131072
PAGE_FRAMES = PAGE_BYTES // 4
MAX_PAGES = 4096
MAX_COMPRESSED = PAGE_BYTES + 4096  # the deck's compressed page buffer
MAGIC = b'OVPGZ004'
ROLES = ('drums', 'harmonics', 'vocal', 'full-mix')
FILES = tuple(f'stems-sidecar-{role}.s16le.pgz' for role in ROLES)
FIRST_BATCH = 2  # chunks in a track's first step, so the first stems are not held up by a full GPU batch


def encode_flac(samples: np.ndarray) -> bytes:
    import soundfile
    stream = io.BytesIO()
    soundfile.write(stream, samples, RATE, format='FLAC', subtype='PCM_16')
    return stream.getvalue()


class StemFile:
    """One paged stem file that fills: data is appended, then the page's table entry is written."""

    def __init__(self, path: Path, total_bytes: int, encode=encode_flac):
        self.pages = -(-total_bytes // PAGE_BYTES)
        self.total, self.encode = total_bytes, encode
        self.end = 24 + 48 * self.pages
        self.written = np.zeros(self.pages, dtype=bool)
        self.file = open(path, 'w+b')
        self.file.write(MAGIC + struct.pack('>IIQ', PAGE_BYTES, self.pages, total_bytes) + bytes(48 * self.pages))
        self.file.flush()

    def encode_page(self, page: int, pcm: np.ndarray):
        raw = np.ascontiguousarray(pcm, dtype='<i2').tobytes()
        if len(raw) != min(PAGE_BYTES, self.total - page * PAGE_BYTES):
            raise ValueError('stem page has the wrong length')
        payload = self.encode(np.frombuffer(raw, dtype='<i2').reshape(-1, 2))
        if not payload or len(payload) > MAX_COMPRESSED:
            raise ValueError('FLAC page exceeds the format limit')
        return page, raw, payload, hashlib.sha256(raw).digest()

    def write_encoded(self, page: int, raw: bytes, payload: bytes, digest: bytes) -> None:
        if self.written[page]:
            return
        self.file.seek(self.end)
        self.file.write(payload)
        self.file.seek(24 + 48 * page)
        self.file.write(struct.pack('>QII', self.end, len(payload), len(raw)) + digest)
        self.end += len(payload)
        self.written[page] = True

    def write(self, page: int, pcm: np.ndarray) -> None:
        if self.written[page]:
            return
        _, raw, payload, digest = self.encode_page(page, pcm)
        self.write_encoded(page, raw, payload, digest)

    def flush(self) -> None:
        self.file.flush()

    def close(self) -> None:
        self.file.close()


class Mix:
    """The track as the separators want it (float32, full scale 1.0) over its 16-bit samples."""

    def __init__(self, samples: np.ndarray):
        self.samples = samples

    def __len__(self):
        return len(self.samples)

    def __getitem__(self, key):
        return self.samples[key].astype(np.float32) / np.float32(32768.0)


class Pass:
    """One separator over one track: overlap-add in any chunk order, with inference.py's window and hops.

    A frame's estimate is final when every chunk that covers it has been added; until then it is not used.
    """

    def __init__(self, sources, chunk: int, hop: int, frames: int, batch: int, allocate):
        if not 0 < hop <= chunk or batch < 1:
            raise ValueError('Invalid inference chunk/hop/batch')
        self.sources, self.chunk, self.hop, self.frames, self.batch = list(sources), chunk, hop, frames, batch
        self.starts = list(range(0, frames, hop))
        self.done = np.zeros(len(self.starts), dtype=bool)
        self.sum = {name: allocate(name, (frames, 2)) for name in self.sources}
        self.weight = allocate('weights', (frames,))
        self.weight[:] = 0
        for audio in self.sum.values():
            audio[:] = 0
        window = np.sin(np.pi * (np.arange(chunk) + 0.5) / chunk) ** 2
        self.window = window.astype(np.float32)
        self.cursor = 0
        self.state = None  # what the separator's begin() set for this track

    def seek(self, frame: int) -> None:
        """Work goes on with the first chunk that covers the frame."""
        frame = min(max(0, frame), self.frames - 1)
        self.cursor = max(0, (frame - self.chunk) // self.hop + 1)

    def next_chunks(self, limit: int) -> list[int]:
        """Up to `limit` chunks not yet done, in playing order from the cursor, then from the start."""
        count = len(self.starts)
        order = list(range(self.cursor, count)) + list(range(0, self.cursor))
        picked = [index for index in order if not self.done[index]][:limit]
        if picked:
            self.cursor = picked[-1] + 1 if picked[-1] + 1 < count else 0
        return picked

    def add(self, indices, mix, infer) -> None:
        chunks = np.zeros((len(indices), self.chunk, 2), dtype=np.float32)
        for row, index in enumerate(indices):
            start = self.starts[index]
            length = min(self.chunk, self.frames - start)
            chunks[row, :length] = mix[start:start + length]
        estimates = infer(chunks)
        for name in self.sources:
            samples = np.asarray(estimates[name])
            if samples.shape != chunks.shape or not np.isfinite(samples).all():
                raise ValueError(f'{name}: expected finite estimates shaped {chunks.shape}')
            for row, index in enumerate(indices):
                start = self.starts[index]
                length = min(self.chunk, self.frames - start)
                self.sum[name][start:start + length] += samples[row, :length] * self.window[:length, None]
        for index in indices:
            start = self.starts[index]
            length = min(self.chunk, self.frames - start)
            self.weight[start:start + length] += self.window[:length]
            self.done[index] = True

    def final(self, first: int, last: int) -> bool:
        """Every chunk covering frames first..last (inclusive) has been added."""
        low = max(0, (first - self.chunk) // self.hop + 1)
        high = min(len(self.starts) - 1, last // self.hop)
        return bool(self.done[low:high + 1].all())

    def estimate(self, name: str, first: int, end: int) -> np.ndarray:
        return self.sum[name][first:end] / self.weight[first:end, None]

    @property
    def complete(self) -> bool:
        return bool(self.done.all())


def read_wav(path: Path) -> np.ndarray:
    with wave.open(str(path), 'rb') as source:
        if (source.getnchannels(), source.getsampwidth(), source.getframerate(), source.getcomptype()) != (2, 2, RATE, 'NONE'):
            raise ValueError('Input must be uncompressed stereo PCM16 WAV at 44100 Hz')
        frames = source.getnframes()
        if not 0 < frames <= MAX_PAGES * PAGE_FRAMES:
            raise ValueError('Input is empty or longer than 4096 stem pages (about 50 minutes)')
        raw = source.readframes(frames)
    if len(raw) != frames * 4:
        raise ValueError('Input WAV is truncated')
    return np.frombuffer(raw, dtype='<i2').reshape(frames, 2)


class Track:
    """One track being separated: its passes, its four files, and which pages are out."""

    def __init__(self, ident, wav: Path, out: Path, plans, emit, allocate=None, encode=encode_flac):
        self.ident, self.emit = ident, emit
        self.samples = read_wav(wav)
        self.frames = len(self.samples)
        self.mix = Mix(self.samples)
        self.pages = -(-self.frames // PAGE_FRAMES)
        out.mkdir(parents=True, exist_ok=True)
        self.files = [StemFile(out / name, self.frames * 4, encode) for name in FILES]
        self.maps = []
        if allocate is None:
            def allocate(name, shape):
                array = np.memmap(out / f'.work-{name}.f32', dtype=np.float32, mode='w+', shape=shape)
                self.maps.append(array)
                return array
        self.passes = [Pass(plan['sources'], plan['chunk'], plan['hop'], self.frames, plan['batch'],
                            lambda name, shape, n=number: allocate(f'{n}-{name}', shape)) for number, plan in enumerate(plans)]
        self.plans = plans
        self.out = out
        self.singles = np.zeros(self.pages, dtype=bool)
        self.started = time.monotonic()
        self.separating = 0.0
        self.first_step = True
        self.reported = 0.0
        self._pool = ThreadPoolExecutor(max_workers=max(1, min(8, os.cpu_count() or 1)))

    def write_full_mix(self) -> None:
        full_file = self.files[3]
        for first in range(0, self.pages, 64):
            batch = [p for p in range(first, min(self.pages, first + 64)) if not full_file.written[p]]
            if not batch:
                continue
            encoded = list(self._pool.map(
                lambda p: full_file.encode_page(p, self.samples[p * PAGE_FRAMES:(p + 1) * PAGE_FRAMES]),
                batch,
            )) if len(batch) > 1 else [full_file.encode_page(batch[0], self.samples[batch[0] * PAGE_FRAMES:(batch[0] + 1) * PAGE_FRAMES])]
            for page, raw, payload, digest in encoded:
                full_file.write_encoded(page, raw, payload, digest)
            full_file.flush()
            self.emit({'event': 'pages', 'id': self.ident, 'role': 3, 'pages': batch})

    def seek(self, frame: int) -> None:
        """Work goes on at the page that holds the frame: a page is only out when all of it is final, so the
        chunks over its first frames come first, not just those over the playhead."""
        frame = min(max(0, frame), self.frames - 1) // PAGE_FRAMES * PAGE_FRAMES
        for one in self.passes:
            one.seek(frame)

    @property
    def complete(self) -> bool:
        return bool(self.singles.all())

    def source(self, name: str):
        for one in self.passes:
            if name in one.sources:
                return one
        raise ValueError(f'No pass yields {name}')

    def step(self, separator) -> None:
        """One batch through every pass, then every page that became whole is written and announced."""
        began = time.monotonic()
        touched = []
        for number, one in enumerate(self.passes):
            indices = one.next_chunks(min(one.batch, FIRST_BATCH) if self.first_step else one.batch)
            if not indices:
                continue
            one.add(indices, self.mix, lambda chunks, n=number: separator(n, self, chunks))
            for index in indices:
                start = one.starts[index]
                touched.append((start // PAGE_FRAMES, min(self.frames - 1, start + one.chunk - 1) // PAGE_FRAMES))
        self.first_step = False
        self.separating += time.monotonic() - began
        ready = []
        for low, high in touched:
            for page in range(low, high + 1):
                if self.singles[page] or page in ready:
                    continue
                first, end = page * PAGE_FRAMES, min(self.frames, (page + 1) * PAGE_FRAMES)
                if all(one.final(first, end - 1) for one in self.passes):
                    ready.append(page)
        ordered = sorted(ready)
        encode_jobs = []
        for page in ordered:
            first, end = page * PAGE_FRAMES, min(self.frames, (page + 1) * PAGE_FRAMES)
            mix = self.samples[first:end].astype(np.int32)
            vocal = np.clip(np.rint(self.source('vocals').estimate('vocals', first, end) * 32768.0), -32768, 32767).astype(np.int32)
            drums = np.clip(np.rint(self.source('drums').estimate('drums', first, end) * 32768.0), -32768, 32767).astype(np.int32)
            rest = np.clip(mix - vocal - drums, -32768, 32767)
            for role, pcm in ((0, drums), (1, rest), (2, vocal)):
                if not self.files[role].written[page]:
                    encode_jobs.append((role, page, pcm.astype('<i2')))
        if encode_jobs:
            encoded_items = list(self._pool.map(
                lambda job: (job[0], *self.files[job[0]].encode_page(job[1], job[2])),
                encode_jobs,
            )) if len(encode_jobs) > 1 else [(encode_jobs[0][0], *self.files[encode_jobs[0][0]].encode_page(encode_jobs[0][1], encode_jobs[0][2]))]
            for role, page, raw, payload, digest in encoded_items:
                self.files[role].write_encoded(page, raw, payload, digest)
        for page in ordered:
            self.singles[page] = True
        if ordered:
            for role in range(3):
                self.files[role].flush()
            for role in range(3):
                self.emit({'event': 'pages', 'id': self.ident, 'role': role, 'pages': ordered})
        now = time.monotonic()
        if ready and (now - self.reported >= 0.5 or self.complete):
            self.reported = now
            built = int(self.singles.sum())
            self.emit({'event': 'progress', 'id': self.ident, 'built': built, 'pages': self.pages,
                       'seconds': round(now - self.started, 2), 'speed': self.speed()})

    def speed(self) -> float:
        """Seconds of audio separated per second spent separating."""
        built = int(self.singles.sum()) * PAGE_FRAMES / RATE
        return round(built / self.separating, 2) if self.separating > 0 else 0.0

    def close(self, keep: bool) -> None:
        self._pool.shutdown(wait=True)
        for file in self.files:
            file.close()
        for array in self.maps:
            array._mmap.close()
        self.maps.clear()
        for path in self.out.glob('.work-*.f32'):
            try:
                path.unlink()
            except OSError:
                pass
        if not keep:
            for name in FILES:
                try:
                    (self.out / name).unlink()
                except OSError:
                    pass


class FakeEngine:
    """A separator stand-in for tests, without torch: fixed, position-dependent shares of the chunk. What a frame
    gets depends on where in its chunks it lies, so any slip in the overlap-add shows."""
    device = 'cpu'

    def __init__(self, chunk=22050, hop=11025, batch=3, delay=0.0):
        self.plans = [{'sources': ['vocals', 'drums'], 'chunk': chunk, 'hop': hop, 'batch': batch}]
        self.delay = delay
        ramp = np.linspace(0.15, 0.45, chunk, dtype=np.float32)[None, :, None]
        self.shares = {'vocals': ramp, 'drums': np.float32(0.6) - ramp}

    def prepare(self, track) -> None:
        pass

    def warm(self) -> None:
        pass

    def infer(self, number, track, chunks):
        if self.delay:
            time.sleep(self.delay * len(chunks))
        return {name: chunks * share for name, share in self.shares.items()}


class RealEngine:
    """The app's separators (inference.Session), loaded once and shared by every open track."""

    def __init__(self, args, emit):
        import inference
        self.inference, self.emit = inference, emit
        registry = inference.manifest()
        if args.preset not in registry['presets']:
            raise ValueError('Unknown separation preset')
        self.session = inference.Session(registry, args.preset, args.model_dir, args.code_dir, args.device, args.vram_bytes, emit)
        self.items = self.session.passes_for(['vocals', 'drums', 'harmonics'])
        self.records = [registry['separators'][item['model']] for item in self.items]
        vram = inference.resolve_vram_bytes(args.device, args.vram_bytes)
        use_mlx = args.device == 'mps' and inference._mlx_available()
        self.plans = [{'sources': item['sources'], 'chunk': record['chunk_frames'], 'hop': record['hop_frames'],
                       'batch': (inference.mlx_batch(record, vram) if use_mlx else inference.gpu_batch(record, vram)) if args.device != 'cpu' else 1}
                      for item, record in zip(self.items, self.records)]

    @property
    def device(self):
        return self.session.device

    def stage(self, stage, pct, message, **details):
        self.emit({'event': 'progress', 'stage': stage, 'pct': round(pct, 1), 'message': message, **details})

    def model(self, number):
        return self.session.separator(self.items[number]['model'], self)

    def warm(self) -> None:
        """Loads every separator of the preset and runs each once on silence: the first run on a GPU sets up
        its kernels and takes seconds, which the first deck that asks should not wait for."""
        for number, plan in enumerate(self.plans):
            targets = tuple(plan['sources'])
            for bsz in sorted({min(plan['batch'], FIRST_BATCH), plan['batch']}):
                silence = np.zeros((bsz, plan['chunk'], 2), dtype=np.float32)
                self.session.accelerated(
                    lambda n=number, s=silence, t=targets: (
                        self.model(n).infer(s, targets=t) if self.records[n].get('family') == 'htdemucs' else self.model(n).infer(s)
                    )
                )

    def prepare(self, track) -> None:
        """The separator's per-track preparation (Demucs: whole-track normalisation), kept with the track."""
        for number, one in enumerate(track.passes):
            model = self.session.accelerated(lambda n=number: self.model(n))
            model.begin(track.mix)
            one.state = {key: getattr(model, key) for key in ('offset', 'scale') if hasattr(model, key)}

    def infer(self, number, track, chunks):
        def attempt():
            model = self.model(number)
            for key, value in (track.passes[number].state or {}).items():
                setattr(model, key, value)
            if self.records[number].get('family') == 'htdemucs':
                return model.infer(chunks, targets=tuple(self.plans[number]['sources']))
            return model.infer(chunks)
        return self.session.accelerated(attempt)


def serve(engine, emit, lines) -> int:
    """`lines` yields request lines (None at end of input). Tracks take turns, one step each."""
    commands = queue.Queue()

    def pump():
        for line in lines:
            commands.put(line)
        commands.put(None)

    threading.Thread(target=pump, daemon=True).start()
    tracks = {}
    turn = 0
    emit({'event': 'ready', 'device': engine.device})
    while True:
        active = [track for track in tracks.values() if not track.complete]
        try:
            line = commands.get(block=not active)
        except queue.Empty:
            line = ''
        if line is None:
            break
        if line and line.strip():
            ident = None
            try:
                request = json.loads(line)
                op, ident = request.get('op'), request.get('id')
                if op == 'quit':
                    break
                if op == 'warm':
                    began = time.monotonic()
                    engine.warm()
                    emit({'event': 'warm', 'seconds': round(time.monotonic() - began, 2), 'device': engine.device})
                    continue
                if op == 'open':
                    if ident in tracks:
                        raise ValueError('That track is already open')
                    track = Track(ident, Path(request['input']), Path(request['out']), engine.plans, emit)
                    tracks[ident] = track
                    emit({'event': 'opened', 'id': ident, 'frames': track.frames, 'pages': track.pages, 'codec': 4, 'sample_rate': RATE})
                    track.write_full_mix()
                    track.seek(int(request.get('frame') or 0))
                    engine.prepare(track)
                elif op == 'seek' and ident in tracks:
                    tracks[ident].seek(int(request.get('frame') or 0))
                elif op == 'close' and ident in tracks:
                    track = tracks.pop(ident)
                    track.close(keep=track.complete)
                    emit({'event': 'closed', 'id': ident})
            except (ValueError, OSError, KeyError, RuntimeError, ImportError, wave.Error) as error:
                broken = tracks.pop(ident, None) if ident is not None else None
                if broken:
                    broken.close(keep=False)
                emit({'event': 'failed', 'id': ident, 'error': f'{type(error).__name__}: {error}'[:2000]})
            continue
        if not active:
            continue
        track = active[turn % len(active)]
        turn += 1
        try:
            track.step(engine.infer)
            if track.complete:
                emit({'event': 'done', 'id': track.ident, 'seconds': round(time.monotonic() - track.started, 2),
                      'speed': track.speed(), 'device': engine.device})
        except (ValueError, OSError, KeyError, RuntimeError, ImportError) as error:
            tracks.pop(track.ident, None)
            track.close(keep=False)
            emit({'event': 'failed', 'id': track.ident, 'error': f'{type(error).__name__}: {error}'[:2000]})
    for track in tracks.values():
        track.close(keep=track.complete)
    return 0


def protocol_writer():
    """The original stdout carries the events; anything a library prints goes to stderr."""
    import os
    channel = os.fdopen(os.dup(sys.stdout.fileno()), 'w', buffering=1, encoding='utf-8')
    sys.stdout = sys.stderr

    def emit(event):
        channel.write(json.dumps(event) + '\n')
        channel.flush()
    return emit


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--preset', default='fast')
    parser.add_argument('--model-dir', type=Path)
    parser.add_argument('--code-dir', type=Path)
    parser.add_argument('--device', choices=('cpu', 'cuda', 'mps'), default='cpu')
    parser.add_argument('--vram-bytes', type=int, default=0)
    parser.add_argument('--fake', action='store_true', help='tests: a stand-in separator, no model and no torch')
    parser.add_argument('--fake-delay', type=float, default=0.0, help='tests: seconds the stand-in takes per chunk')
    args = parser.parse_args(argv)
    emit = protocol_writer()
    try:
        if args.fake:
            engine = FakeEngine(delay=args.fake_delay)
        else:
            if args.model_dir is None or args.code_dir is None:
                raise ValueError('Give --model-dir and --code-dir')
            engine = RealEngine(args, emit)
    except (ValueError, OSError, ImportError, RuntimeError, KeyError) as error:
        emit({'event': 'failed', 'error': f'{type(error).__name__}: {error}'[:2000]})
        return 1
    return serve(engine, emit, iter(sys.stdin.readline, ''))


if __name__ == '__main__':
    raise SystemExit(main())
