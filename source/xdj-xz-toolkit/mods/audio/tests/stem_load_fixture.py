"""A USB with two full-length tracks and their OverCue sets, for bench_stem_load.c and test_stem_load.c. Needs ffmpeg.

    python3 stem_load_fixture.py <empty folder> [seconds=240] [other catalog entries=2000]

Per track: a 44.1 kHz FLAC and four 96 kHz FLAC stem files with their page tables, as OverCue Desktop writes them.
The stems are band-limited noise, so they compress about as badly as dense music; the full mix is their exact sum."""
import array
import hashlib
import json
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from flac_fixture import ffmpeg_flac

PAGE = 131072


def noise(colour, seed, level, seconds):
    mono = array.array('h', subprocess.run(
        ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 'lavfi', '-i',
         f'anoisesrc=r=96000:c={colour}:s={seed}:d={seconds}:a={level},lowpass=f=12000,lowpass=f=12000,lowpass=f=12000',
         '-f', 's16le', '-ac', '1', 'pipe:1'], check=True, stdout=subprocess.PIPE).stdout)
    stereo = array.array('h', bytes(len(mono) * 4))
    stereo[0::2] = mono
    stereo[1::2] = mono[700:] + mono[:700]
    return stereo


def role_file(path, raw, pool):
    pages = [raw[i:i + PAGE] for i in range(0, len(raw), PAGE)]
    packed = list(pool.map(lambda page: ffmpeg_flac(page, 96000), pages))
    offset = 24 + 48 * len(pages)
    table = b'OVPGZ003' + struct.pack('>IIQ', PAGE, len(pages), len(raw))
    for page, part in zip(pages, packed):
        table += struct.pack('>QII', offset, len(part), len(page)) + hashlib.sha256(page).digest()
        offset += len(part)
    path.write_bytes(table + b''.join(packed))
    return hashlib.sha256(raw).hexdigest(), hashlib.sha256(table).hexdigest()


def main():
    root = Path(sys.argv[1])
    seconds = int(sys.argv[2]) if len(sys.argv) > 2 else 240
    others = int(sys.argv[3]) if len(sys.argv) > 3 else 2000
    tracks = {}
    with ThreadPoolExecutor(16) as pool:
        for n in (1, 2):
            source = root / f'Contents/artist/track{n}.flac'
            folder = root / f'CDJMODS/stems/{n:016x}'
            source.parent.mkdir(parents=True, exist_ok=True)
            folder.mkdir(parents=True, exist_ok=True)
            parts = [noise(c, n * 10 + r, a, seconds) for r, (c, a) in enumerate((('white', .5), ('pink', .5), ('brown', .5)))]
            full = array.array('h', map(lambda a, b, c: max(-32768, min(32767, a + b + c)), *parts))
            entry = {'file_path': f'/Contents/artist/track{n}.flac', 'bundle': folder.name, 'frames': len(full) // 2,
                     'three_part': 2, 'page_bytes': PAGE, 'page_codec': 'flac-96k', 'sample_rate': 96000}
            for role, pcm in (('drums', parts[0]), ('harmonics', parts[1]), ('vocal', parts[2]), ('full-mix', full)):
                key = role.replace('-', '_')
                entry[key + '_sha256'], entry[key + '_page_table_sha256'] = role_file(
                    folder / f'stems-sidecar-{role}.s16le.pgz', pcm.tobytes(), pool)
            subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 's16le', '-ar', '96000', '-ac', '2', '-i', 'pipe:0',
                            '-ar', '44100', '-c:a', 'flac', str(source)], input=full.tobytes(), check=True)
            entry['source_size'] = source.stat().st_size
            entry['source_sha256'] = hashlib.sha256(source.read_bytes()).hexdigest()
            tracks[str(n)] = entry
    # Sets of XZ Mods' own app gave no source_size before it read AAC tracks: a track the catalog does not name must then be hashed to be sure.
    without_size = {key: value for key, value in tracks['1'].items() if key != 'source_size'}
    for k in range(others):
        tracks[str(100 + k)] = dict(without_size, file_path=f'/Contents/other/{k:05d} some track name.flac', bundle=f'{k + 4096:016x}',
                                    source_sha256=hashlib.sha256(b'%d' % k).hexdigest())
    (root / 'CDJMODS/index.json').write_text(json.dumps({'schema': 'overcue-index/1', 'tracks': tracks}))


if __name__ == '__main__':
    main()
