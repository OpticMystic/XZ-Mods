# SPDX-License-Identifier: MIT
"""Encode bounded OverCue FLAC pages in the managed audio environment.

No separation, resampling, gain or channel conversion occurs here. The frozen
backend verifies the result with the same C reader used by the device.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import threading

import numpy as np
import soundfile as sf

ROLES = ('vocal', 'instrumental', 'drums', 'harmonics', 'vocals-drums', 'vocals-harmonics', 'full-mix')
PAGE_BYTES = 131072
# Page container per sample rate (FORMAT.md): the magic tells the reader which rate the FLAC pages hold.
MAGIC = {96000: b'OVPGZ003', 44100: b'OVPGZ004'}
_CACHE_LIMIT = 1024
_CACHE_LOCK = threading.Lock()
_PAGE_CACHE = None


def _worker_count():
    return max(1, min(24, os.cpu_count() or 1))


def _encode_page(page, rate, verify, level=None):
    """``level`` is a FLAC level, 0 to 8; None is libsndfile's own default (5), what the OverCue roles use."""
    expanded = len(page)
    digest = hashlib.sha256(page).digest()
    cache = _PAGE_CACHE
    cache_key = (rate, verify, level, expanded, digest) if cache is not None else None
    if cache_key is not None:
        cached = cache.get(cache_key)
        if cached is not None:
            return cached, digest, expanded
    samples = np.frombuffer(page, dtype='<i2').reshape(-1, 2)
    stream = io.BytesIO()
    options = {} if level is None else {'compression_level': level / 8}
    sf.write(stream, samples, rate, format='FLAC', subtype='PCM_16', **options)
    payload = stream.getvalue()
    if not payload or len(payload) > expanded + 65536:
        raise ValueError('FLAC page exceeds the format limit')
    if verify:
        decoded, decoded_rate = sf.read(io.BytesIO(payload), dtype='int16', always_2d=True)
        if decoded_rate != rate or decoded.shape != samples.shape or memoryview(decoded.astype('<i2')).cast('B') != memoryview(page).cast('B'):
            raise ValueError('FLAC page did not decode to the original PCM')
    if cache_key is not None:
        with _CACHE_LOCK:
            if len(cache) < _CACHE_LIMIT:
                cache[cache_key] = payload
    return payload, digest, expanded


def pack(raw, target, rate=96000, verify=True, pool=None, level=None):
    if rate not in MAGIC:
        raise ValueError('Unsupported OverCue sample rate')
    size = raw.stat().st_size
    if not 0 < size <= PAGE_BYTES * 4096 or size % 4:
        raise ValueError('Invalid OverCue PCM length')
    count = -(-size // PAGE_BYTES)
    header = MAGIC[rate] + struct.pack('>IIQ', PAGE_BYTES, count, size)
    table, pcm, offset = bytearray(), hashlib.sha256(), 24 + 48 * count
    owned_pool = None
    workers = _worker_count()
    if pool is None and count > 1 and workers > 1:
        owned_pool = ThreadPoolExecutor(max_workers=min(count, workers))
        pool = owned_pool
    batch_size = max(1, workers * 4) if pool is not None else 1
    created = False
    try:
        with raw.open('rb') as source, target.open('xb') as output:
            created = True
            output.seek(offset)
            for first in range(0, count, batch_size):
                span = min(batch_size, count - first)
                expected_chunk = min(span * PAGE_BYTES, size - first * PAGE_BYTES)
                chunk = source.read(expected_chunk)
                if len(chunk) != expected_chunk:
                    raise ValueError('PCM changed while encoding')
                pcm.update(chunk)
                view = memoryview(chunk)
                pages = [view[i * PAGE_BYTES:min(len(chunk), (i + 1) * PAGE_BYTES)] for i in range(span)]
                if pool is not None and len(pages) > 1:
                    encoded = list(pool.map(lambda p: _encode_page(p, rate, verify, level), pages))
                else:
                    encoded = [_encode_page(p, rate, verify, level) for p in pages]
                payloads = []
                for payload, digest, expanded in encoded:
                    table += struct.pack('>QII', offset, len(payload), expanded) + digest
                    payloads.append(payload)
                    offset += len(payload)
                output.writelines(payloads)
            if source.read(1):
                raise ValueError('PCM changed while encoding')
            output.seek(0)
            output.write(header + table)
    except BaseException:
        if created:
            target.unlink(missing_ok=True)
        raise
    finally:
        if owned_pool is not None:
            owned_pool.shutdown(wait=True)
    return {'sha256': pcm.hexdigest(), 'page_table_sha256': hashlib.sha256(header + table).hexdigest()}


def main():
    global _PAGE_CACHE
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--roles', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--rate', type=int, choices=sorted(MAGIC), default=96000)
    parser.add_argument('--no-verify', action='store_true',
                        help='Skip the Python decode check when xz-overcue-check verifies the output')
    args = parser.parse_args()
    args.output.mkdir(exist_ok=False)
    _PAGE_CACHE = {}
    try:
        with ThreadPoolExecutor(max_workers=_worker_count()) as pool:
            result = {
                role: pack(args.roles / (role + '.s16le'), args.output / f'stems-sidecar-{role}.s16le.pgz',
                           args.rate, verify=not args.no_verify, pool=pool)
                for role in ROLES
            }
        (args.output / 'result.json').write_text(json.dumps(result), encoding='utf-8')
    except BaseException:
        shutil.rmtree(args.output, ignore_errors=True)
        raise
    finally:
        _PAGE_CACHE = None


if __name__ == '__main__':
    main()
