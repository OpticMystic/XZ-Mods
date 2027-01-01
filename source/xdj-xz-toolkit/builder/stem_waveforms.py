# SPDX-License-Identifier: MIT
"""Per-stem scrolling and overview waveforms for a stem bundle, in the files the XZ runtime reads.

mods/ui/layered_wave_source.c (STEMS look) reads stems-{drums,harmonics,vocal}-waveform.2EX: PMAI with a
PWV7 section, 24-byte section header, 3-byte entries (low, mid, high), each stem's bands summed per column.
mods/audio/overcue_file.c load_wave reads stems-{drums,harmonics,vocal}-waveform.EXT: the first PWV3
section, 24-byte header, entry size 1, low 5 bits = height (the per-stem overview strips).

Both run at rekordbox's 150 columns per second from the start of the role PCM: exactly 640 frames per column
at 96 kHz and 294 at 44.1 kHz, so column i of a stem lines up with column i of the track's own ANLZ0000.2EX.

Run in the import environment (numpy, scipy, soundfile):
    python -I stem_waveforms.py --roles <overcue_roles output> --output <folder>
    python -I stem_waveforms.py --bundle <CDJMODS/stems/<bundle>> --scratch <empty folder> --output <folder>
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import zlib

import numpy as np
from scipy.fft import ifft, rfft
from scipy.signal import butter, firwin, resample_poly, sosfiltfilt

STEMS = ('drums', 'harmonics', 'vocal')
RATE = 96000  # the rate of roles that do not state one
COLUMNS_PER_SECOND = 150
COLUMN_FRAMES = RATE // COLUMNS_PER_SECOND
# Crossovers of the low/mid/high families that builder/tests/verify_three_band_order.py matched to
# rekordbox's PWV7 bytes; that script reads them from here.
BAND_HZ = ((30, 250), (250, 2000), (2000, 16000))
FILTER_ORDER = 6
# Each band is analysed at the lowest rate that still holds it: 6 kHz for low and mid, 48 kHz for high at
# 96 kHz; 6.3 kHz and the full 44.1 kHz at 44.1 kHz. Every factor divides the column and the margin.
DECIMATION = (16, 16, 2)
# Zero-phase filtering and the Hilbert envelope settle within this many frames of real context.
MARGIN = 32768
PROFILES = {96000: (DECIMATION, MARGIN), 44100: ((7, 7, 1), 294 * 112)}
CHUNK_COLUMNS = 2048
DETAIL_FULL = 127
OVERVIEW_FULL = 31
SECTION_HEADER = 24
PMAI_HEADER = 28
PMAI_TAIL = bytes.fromhex('00000001000100000001000000000000')
SECTION_TAIL = 0x00960000
PAGE_BYTES = 131072


def detail_file(stem):
    return f'stems-{stem}-waveform.2EX'


def overview_file(stem):
    return f'stems-{stem}-waveform.EXT'


def column_frames(rate):
    if rate not in PROFILES:
        raise ValueError(f'Unsupported stem sample rate {rate}')
    return rate // COLUMNS_PER_SECOND


def columns(frames, rate=RATE):
    return -(-frames // column_frames(rate))


def bytes_for_frames(frames, rate=RATE):
    """Bytes the six waveform files add to a bundle of this many role frames (before cluster slack)."""
    n = columns(frames, rate)
    per_stem = 2 * (PMAI_HEADER + SECTION_HEADER) + 3 * n + n
    return len(STEMS) * per_stem


BYTES_PER_MINUTE = bytes_for_frames(RATE * 60) - bytes_for_frames(0)


def _hilbert_envelope(sig):
    """Exact analytic-signal magnitude |hilbert(sig)| via real-input rfft + complex64 ifft."""
    n = sig.shape[-1]
    xf = rfft(sig, axis=-1)
    full = np.zeros(sig.shape[:-1] + (n,), dtype=np.complex64)
    if n % 2 == 0:
        full[..., 0] = xf[..., 0]
        full[..., 1:n // 2] = xf[..., 1:n // 2] * np.float32(2.0)
        full[..., n // 2] = xf[..., n // 2]
    else:
        full[..., 0] = xf[..., 0]
        full[..., 1:(n + 1) // 2] = xf[..., 1:] * np.float32(2.0)
    return np.abs(ifft(full, axis=-1, overwrite_x=True))


def analyse(pcm, scale, rate=RATE):
    """Per-column band amplitudes (n, 3) on 0..127 and overview heights (n,) on 0..31.

    pcm is (frames, 2) int16; scale maps the sum of both channels to full scale 1.0. Each band is a
    zero-phase Butterworth band-pass (so adjacent bands meet at -6 dB and sum flat), and its column value
    is the peak of the band's Hilbert envelope: a full-scale sine fills its band at 127 at any frequency,
    and its overview column at 31.
    """
    frames = len(pcm)
    count = columns(frames, rate)
    step, (decimation, context) = column_frames(rate), PROFILES[rate]
    filters = [butter(FILTER_ORDER, band, 'bandpass', fs=rate / factor, output='sos')
               for band, factor in zip(BAND_HZ, decimation)]
    fir_steps = []
    previous = 1
    for factor in sorted(set(decimation) - {1}):
        down = factor // previous
        fir_steps.append((factor, previous, down, firwin(2 * 10 * down + 1, 1.0 / down, window=('kaiser', 5.0)).astype(np.float32)))
        previous = factor
    by_factor = {}
    for band, (sos, factor) in enumerate(zip(filters, decimation)):
        by_factor.setdefault(factor, []).append((band, sos))
    detail = np.empty((count, 3), np.uint8)
    overview = np.empty(count, np.uint8)
    for first in range(0, count, CHUNK_COLUMNS):
        n = min(count, first + CHUNK_COLUMNS) - first
        start = first * step
        mono = _mono(pcm, start - context, start + n * step + context, scale)
        decimated = {1: mono}
        for factor, prev, down, window in fir_steps:
            decimated[factor] = resample_poly(decimated[prev], 1, down, window=window)
        for factor, items in by_factor.items():
            margin, width = context // factor, step // factor
            sig = decimated[factor]
            if len(items) > 1:
                filtered = np.stack([sosfiltfilt(sos, sig).astype(np.float32) for _, sos in items], axis=0)
                envelopes = _hilbert_envelope(filtered)
                for idx, (band, _) in enumerate(items):
                    peak = envelopes[idx, margin:margin + n * width].reshape(n, width).max(axis=1)
                    detail[first:first + n, band] = np.minimum(DETAIL_FULL, np.rint(peak * DETAIL_FULL))
            else:
                band, sos = items[0]
                envelope = _hilbert_envelope(sosfiltfilt(sos, sig).astype(np.float32))
                peak = envelope[margin:margin + n * width].reshape(n, width).max(axis=1)
                detail[first:first + n, band] = np.minimum(DETAIL_FULL, np.rint(peak * DETAIL_FULL))
        peak = np.abs(mono[context:context + n * step]).reshape(n, step).max(axis=1)
        overview[first:first + n] = np.minimum(OVERVIEW_FULL, np.rint(peak * OVERVIEW_FULL))
    return detail, overview


def _mono(pcm, start, stop, scale):
    out = np.zeros(stop - start, np.float32)
    low, high = max(start, 0), min(stop, len(pcm))
    if high > low:
        seg = pcm[low:high]
        out[low - start:high - start] = (seg[:, 0].astype(np.float32) + seg[:, 1].astype(np.float32)) * np.float32(scale)
    return out


def _section(tag, entry_size, entries, count):
    return tag + struct.pack('>IIIII', SECTION_HEADER, SECTION_HEADER + len(entries), entry_size, count, SECTION_TAIL) + entries


def _anlz(section):
    return b'PMAI' + struct.pack('>II', PMAI_HEADER, PMAI_HEADER + len(section)) + PMAI_TAIL + section


def encode_detail(detail):
    return _anlz(_section(b'PWV7', 3, np.ascontiguousarray(detail, np.uint8).tobytes(), len(detail)))


def encode_overview(overview):
    return _anlz(_section(b'PWV3', 1, np.ascontiguousarray(overview, np.uint8).tobytes(), len(overview)))


def write(stems, headroom_gain, output, rate=RATE):
    """stems maps each STEMS name to (frames, 2) int16 PCM of the same length at ``rate``; writes the six files."""
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    lengths = {len(stems[stem]) for stem in STEMS}
    if len(lengths) != 1 or not lengths.pop():
        raise ValueError('Stem waveforms need three non-empty stems of the same length')
    if not 0 < headroom_gain <= 1:
        raise ValueError('Headroom gain must be in (0, 1]')
    scale = 1 / (2 * 32768 * headroom_gain)
    with ThreadPoolExecutor(max_workers=len(STEMS)) as pool:
        analysed = dict(zip(STEMS, pool.map(lambda stem: analyse(stems[stem], scale, rate), STEMS)))
    for stem, (detail, overview) in analysed.items():
        (output / detail_file(stem)).write_bytes(encode_detail(detail))
        (output / overview_file(stem)).write_bytes(encode_overview(overview))


class RawPcm:
    """(frames, 2) s16le PCM in a file, read one slice at a time so no handle outlives a read."""

    def __init__(self, path, frames):
        self.path, self.frames = path, frames

    def __len__(self):
        return self.frames

    def __getitem__(self, span):
        start, stop, _ = span.indices(self.frames)
        return np.fromfile(self.path, '<i2', count=max(0, stop - start) * 2, offset=start * 4).reshape(-1, 2)


def _roles(folder):
    folder = Path(folder)
    result = json.loads((folder / 'result.json').read_text(encoding='utf-8'))
    frames = result['frames']
    stems = {}
    for stem in STEMS:
        path = folder / Path(result['roles'][stem]['file']).name
        if path.stat().st_size != frames * 4:
            raise ValueError(f'{path.name}: rendered PCM length does not match result.json')
        stems[stem] = RawPcm(path, frames)
    return stems, float(result['headroom_gain']), int(result.get('sample_rate', RATE))


MAGIC = {96000: (b'OVPGZ001', b'OVPGZ003'), 44100: (b'OVPGZ004',)}


def _decode_bundle_page(args):
    path_name, number, magic, rate, payload, expanded, expected_sha = args
    if magic == b'OVPGZ001':
        page = zlib.decompressobj().decompress(payload, expanded + 1)
    else:
        import soundfile
        pcm, decoded_rate = soundfile.read(io.BytesIO(payload), dtype='int16', always_2d=True)
        if decoded_rate != rate:
            raise ValueError(f'{path_name}: page {number} is not at {rate} Hz')
        page = pcm.astype('<i2').tobytes()
    if len(page) != expanded or hashlib.sha256(page).digest() != expected_sha:
        raise ValueError(f'{path_name}: page {number} failed verification')
    return page


def _expand_role(path, frames, target, rate=RATE, pool=None):
    """Decode an OVPGZ001 (zlib) or OVPGZ003/OVPGZ004 (FLAC) role to raw s16le, checking every page hash."""
    path_name = Path(path).name
    with open(path, 'rb') as source, open(target, 'wb') as output:
        header = source.read(24)
        magic, (page_bytes, count, total) = header[:8], struct.unpack('>IIQ', header[8:24])
        if magic not in MAGIC[rate] or page_bytes != PAGE_BYTES or total != frames * 4:
            raise ValueError(f'{path_name}: not a stem role of this bundle')
        table = source.read(48 * count)
        batch = 32
        for first in range(0, count, batch):
            tasks = []
            for number in range(first, min(count, first + batch)):
                offset, compressed, expanded = struct.unpack_from('>QII', table, number * 48)
                source.seek(offset)
                payload = source.read(compressed)
                expected_sha = table[number * 48 + 16:number * 48 + 48]
                tasks.append((path_name, number, magic, rate, payload, expanded, expected_sha))
            pages = list(pool.map(_decode_bundle_page, tasks)) if pool is not None and len(tasks) > 1 else [_decode_bundle_page(t) for t in tasks]
            for page in pages:
                output.write(page)


def _bundle(folder, scratch):
    folder = Path(folder)
    manifest = json.loads((folder / 'overcue-manifest.json').read_text(encoding='utf-8'))
    runtime = manifest['runtime']
    frames, rate = runtime['frames'], int(runtime.get('sample_rate', RATE))
    if rate not in MAGIC:
        raise ValueError(f'Unsupported stem sample rate {rate}')
    workers = max(1, min(12, os.cpu_count() or 1))
    stems = {}
    with ThreadPoolExecutor(max_workers=workers) as page_pool, \
         ThreadPoolExecutor(max_workers=len(STEMS)) as stem_pool:
        futures = {}
        for stem in STEMS:
            raw = Path(scratch) / f'{stem}.s16le'
            futures[stem] = (raw, stem_pool.submit(_expand_role, folder / f'stems-sidecar-{stem}.s16le.pgz', frames, raw, rate, page_pool))
        for stem in STEMS:
            raw, future = futures[stem]
            future.result()
            stems[stem] = RawPcm(raw, frames)
    return stems, float(runtime.get('headroom_gain', 1)), rate


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--roles', type=Path)
    source.add_argument('--bundle', type=Path)
    parser.add_argument('--scratch', type=Path, help='empty folder for the decoded roles; the caller deletes it')
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args(argv)
    if args.bundle and not args.scratch:
        parser.error('--bundle needs --scratch')
    args.output.mkdir(parents=True, exist_ok=False)
    stems, gain, rate = _roles(args.roles) if args.roles else _bundle(args.bundle, args.scratch)
    write(stems, gain, args.output, rate)
    print(json.dumps({'status': 'complete', 'output': str(args.output)}))
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError, KeyError, struct.error) as error:
        print(json.dumps({'status': 'failed', 'error': str(error)}), file=sys.stderr)
        raise SystemExit(1)
