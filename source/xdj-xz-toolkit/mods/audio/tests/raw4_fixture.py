"""Raw four-stem sets (audio/RAW4.md) for tests, without the desktop app: XZ_STEMS/index.json and the four page files.

FFmpeg encodes the FLAC pages; the desktop app uses libsndfile's encoder, checked by builder/tests/test_raw4.py.
"""
import array
import hashlib
import json
import struct
import subprocess
from concurrent.futures import ThreadPoolExecutor

PAGE = 131072
STEMS = ('vocal', 'drums', 'bass', 'inst')
KEYS = {'vocal': 'vocal', 'drums': 'drums', 'bass': 'bass', 'inst': 'instrumental'}


def flac_page(raw, rate=44100):
    """One page as a FLAC level 0 stream with its exact length in STREAMINFO."""
    payload = bytearray(subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 's16le', '-ar', str(rate), '-ac', '2',
                                        '-i', 'pipe:0', '-c:a', 'flac', '-compression_level', '0', '-f', 'flac', 'pipe:1'],
                                       input=raw, capture_output=True, check=True).stdout)
    value = int.from_bytes(payload[18:26], 'big')
    payload[18:26] = ((value & ~((1 << 36) - 1)) | (len(raw) // 4)).to_bytes(8, 'big')
    return bytes(payload)


def pack(raw, rate=44100):
    """(file bytes, PCM SHA-256, page-table SHA-256)."""
    pages = [raw[i:i + PAGE] for i in range(0, len(raw), PAGE)]
    with ThreadPoolExecutor(8) as pool:
        packed = list(pool.map(lambda page: flac_page(page, rate), pages))
    offset = 24 + 48 * len(pages)
    table = {44100: b'OVPGZ004', 96000: b'OVPGZ003'}[rate] + struct.pack('>IIQ', PAGE, len(pages), len(raw))
    for page, part in zip(pages, packed):
        table += struct.pack('>QII', offset, len(part), len(page)) + hashlib.sha256(page).digest()
        offset += len(part)
    return table + b''.join(packed), hashlib.sha256(raw).hexdigest(), hashlib.sha256(table).hexdigest()


def split(full):
    """Four stems that add up to the track, sample for sample, each unlike the others."""
    half = len(full) // 2 & ~1
    turned = full[half:] + full[:half]
    vocal = array.array('h', (v >> 2 for v in turned))
    bass = array.array('h', (v // 5 for v in full))
    drums = array.array('h', ((a - b) >> 3 for a, b in zip(full, turned)))
    inst = array.array('h', (f - v - b - d for f, v, b, d in zip(full, vocal, bass, drums)))
    return {'vocal': vocal, 'drums': drums, 'bass': bass, 'inst': inst}


def bundle(root, stems, name='full.wav', number='1', folder='00112233445566aa', rate=44100, **changes):
    """Adds root's set for root/Contents/a/<name>; stems as split() gives them. Returns its folder."""
    source = root / 'Contents/a' / name
    data = source.read_bytes()
    target = root / 'XZ_STEMS' / folder
    target.mkdir(parents=True, exist_ok=True)
    entry = {'bundle': folder, 'file_path': '/Contents/a/' + name, 'frames': len(stems['vocal']) // 2, 'stems': 4, 'page_bytes': PAGE,
             'page_codec': 'flac-44k1', 'sample_rate': rate, 'source_sha256': hashlib.sha256(data).hexdigest(), 'source_size': len(data),
             'separation': 'test'}
    for stem in STEMS:
        file, entry[KEYS[stem] + '_sha256'], entry[KEYS[stem] + '_page_table_sha256'] = pack(stems[stem].tobytes(), rate)
        (target / f'stem-{stem}.s16le.pgz').write_bytes(file)
    entry.update(changes)
    path = root / 'XZ_STEMS/index.json'
    index = json.loads(path.read_text()) if path.exists() else {'schema': 'xz-raw4-index/1', 'keyed_by': 'export.pdb', 'tracks': {},
                                                                'tracks_onelibrary': {}}
    index['tracks'][number] = entry
    path.write_text(json.dumps(index))
    return target
