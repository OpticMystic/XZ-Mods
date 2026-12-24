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

import numpy as np
import soundfile as sf

ROLES = ('vocal', 'instrumental', 'drums', 'harmonics', 'vocals-drums', 'vocals-harmonics', 'full-mix')
PAGE_BYTES = 131072
# Page container per sample rate (FORMAT.md): the magic tells the reader which rate the FLAC pages hold.
MAGIC = {96000: b'OVPGZ003', 44100: b'OVPGZ004'}


def _worker_count():
    return max(1, min(12, os.cpu_count() or 1))


def _encode_page(page, rate, verify):
    samples = np.frombuffer(page, dtype='<i2').reshape(-1, 2)
    stream = io.BytesIO()
    sf.write(stream, samples, rate, format='FLAC', subtype='PCM_16')
    payload = stream.getvalue()
    if not payload or len(payload) > len(page) + 65536:
        raise ValueError('FLAC page exceeds the format limit')
    if verify:
        decoded, decoded_rate = sf.read(io.BytesIO(payload), dtype='int16', always_2d=True)
        if decoded_rate != rate or decoded.shape != samples.shape or decoded.astype('<i2').tobytes() != page:
            raise ValueError('FLAC page did not decode to the original PCM')
    return payload, hashlib.sha256(page).digest(), len(page)


def pack(raw, target, rate=96000, verify=True, pool=None):
    if rate not in MAGIC:
        raise ValueError('Unsupported OverCue sample rate')
    size = raw.stat().st_size
    if not 0 < size <= PAGE_BYTES * 4096 or size % 4:
        raise ValueError('Invalid OverCue PCM length')
    count = -(-size // PAGE_BYTES)
    header = MAGIC[rate] + struct.pack('>IIQ', PAGE_BYTES, count, size)
    table, pcm, offset = bytearray(), hashlib.sha256(), 24 + 48 * count
    owned_pool = None
    if pool is None and count > 1:
        workers = min(count, _worker_count())
        if workers > 1:
            owned_pool = ThreadPoolExecutor(max_workers=workers)
            pool = owned_pool
    batch_size = max(1, _worker_count() * 2) if pool is not None else 1
    created = False
    try:
        with raw.open('rb') as source, target.open('xb') as output:
            created = True
            output.seek(offset)
            for first in range(0, count, batch_size):
                pages = []
                for number in range(first, min(count, first + batch_size)):
                    page = source.read(PAGE_BYTES)
                    if len(page) != min(PAGE_BYTES, size - number * PAGE_BYTES):
                        raise ValueError('PCM changed while encoding')
                    pcm.update(page)
                    pages.append(page)
                if pool is not None and len(pages) > 1:
                    encoded = list(pool.map(lambda page: _encode_page(page, rate, verify), pages))
                else:
                    encoded = [_encode_page(page, rate, verify) for page in pages]
                for payload, digest, expanded in encoded:
                    table += struct.pack('>QII', offset, len(payload), expanded) + digest
                    output.write(payload)
                    offset += len(payload)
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--roles', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--rate', type=int, choices=sorted(MAGIC), default=96000)
    parser.add_argument('--no-verify', action='store_true',
                        help='Skip the Python decode check when xz-overcue-check verifies the output')
    args = parser.parse_args()
    args.output.mkdir(exist_ok=False)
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


if __name__ == '__main__':
    main()
