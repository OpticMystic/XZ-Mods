# SPDX-License-Identifier: MIT
"""Split a 44.1 kHz mix into four stems that add up to it sample for sample, as FLAC level 0 pages.

Input: the canonical 16-bit 44.1 kHz stereo WAV of the track (what the decks and the separation read) and its vocal,
drum and bass estimates as WAVs of the same length. An estimate's stored PCM is true * gain * 32767 (inference.py
encode_part), or plain 16-bit audio with gain "pcm".

Output folder: one s16le.pgz per stem (overcue_flac_pack.py's page container, OVPGZ004, with FLAC level 0 pages), the
raw drums, vocal and harmonics (inst + bass) the waveform step draws from, and result.json.

"inst" is the mix minus the other three, in whole 16-bit steps, so vocal + drums + bass + inst is the mix exactly. Where
that remainder does not fit 16 bits (loud estimates that disagree with a full-scale mix), the rest goes back into the
other three; it always fits, because the mix itself is 16-bit.

Run with ``python -I raw4_render.py`` in the import environment (numpy, soundfile).
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
from pathlib import Path
import shutil
import sys
import wave

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))  # -I leaves the script's own folder out
import overcue_flac_pack  # noqa: E402

RATE = 44100
MAX_FRAMES = (4096 * 131072 // 4) * 147 // 320  # the track length every other stage takes: about 23 minutes
CHUNK = 1 << 18
STEMS = ('vocal', 'drums', 'bass', 'inst')
FLAC_LEVEL = 0
LOW, HIGH = -32768, 32767


def open_wav(path):
    source = wave.open(str(path), 'rb')
    if (source.getnchannels(), source.getsampwidth(), source.getframerate(), source.getcomptype()) != (2, 2, RATE, 'NONE'):
        source.close()
        raise ValueError(f'{Path(path).name}: expected uncompressed stereo PCM16 WAV at 44100 Hz')
    return source


def split(mix, estimates):
    """mix: (n, 2) int16. estimates: vocal, drums, bass as arrays in 16-bit steps. Four int16 arrays adding up to mix."""
    parts = [np.clip(np.rint(estimates[name]), LOW, HIGH).astype(np.int32) for name in STEMS[:3]]
    inst = mix.astype(np.int32) - parts[0] - parts[1] - parts[2]
    excess = inst - np.clip(inst, LOW, HIGH)
    if excess.any():
        # Too large a remainder: hand it back, first to the part that lies furthest the other way.
        at = np.nonzero(excess)
        left, held = excess[at], np.stack([part[at] for part in parts])
        order = np.argsort(np.where(left > 0, held, -held), axis=0)
        rows = np.arange(left.size)
        for rank in range(3):
            chosen = order[rank], rows
            room = np.where(left > 0, HIGH - held[chosen], LOW - held[chosen])
            give = np.where(left > 0, np.minimum(left, room), np.maximum(left, room))
            held[chosen] += give
            left = left - give
        if left.any():
            raise ValueError('The four stems cannot add up to the mix')
        for part, values in zip(parts, held):
            part[at] = values
        inst = mix.astype(np.int32) - parts[0] - parts[1] - parts[2]
    result = [part.astype('<i2') for part in (*parts, inst)]
    if not np.array_equal(sum(part.astype(np.int32) for part in result), mix):
        raise ValueError('The four stems do not add up to the mix')
    return dict(zip(STEMS, result))


def render(mix_path, estimates, output, level=FLAC_LEVEL):
    """estimates: {'vocal'|'drums'|'bass': (path, gain or None)}."""
    for name in STEMS[:3]:
        gain = estimates[name][1]
        if gain is not None and not (math.isfinite(gain) and gain > 0):
            raise ValueError('Stem gains must be finite and positive')
    output = Path(output)
    output.mkdir(exist_ok=False)
    try:
        return _render(mix_path, estimates, output, level)
    except BaseException:
        shutil.rmtree(output, ignore_errors=True)
        raise


def _render(mix_path, estimates, output, level):
    raw = {name: output / (name + '.s16le') for name in (*STEMS, 'harmonics')}
    digests = {name: hashlib.sha256() for name in raw}
    sources = {'mix': open_wav(mix_path), **{name: open_wav(estimates[name][0]) for name in STEMS[:3]}}
    files = {name: path.open('xb') for name, path in raw.items()}
    try:
        frames = sources['mix'].getnframes()
        if not 0 < frames <= MAX_FRAMES:
            raise ValueError('Track is empty or longer than stems allow (about 23 minutes)')
        if any(source.getnframes() != frames for source in sources.values()):
            raise ValueError('The mix and its stems must have exactly the same frame count')
        for start in range(0, frames, CHUNK):
            count = min(CHUNK, frames - start)
            pcm = {}
            for name, source in sources.items():
                data = source.readframes(count)
                if len(data) != count * 4:
                    raise ValueError('WAV data is truncated')
                pcm[name] = np.frombuffer(data, dtype='<i2').reshape(count, 2)
            scaled = {name: pcm[name].astype(np.float64) if estimates[name][1] is None
                      else pcm[name] * (32768.0 / (estimates[name][1] * 32767.0)) for name in STEMS[:3]}
            stems = split(pcm['mix'], scaled)
            # What the three-layer waveform shows as harmonics; drawn, never played.
            stems['harmonics'] = np.clip(stems['inst'].astype(np.int32) + stems['bass'], LOW, HIGH).astype('<i2')
            for name, part in stems.items():
                view = memoryview(np.ascontiguousarray(part)).cast('B')
                files[name].write(view)
                digests[name].update(view)
    finally:
        for handle in (*files.values(), *sources.values()):
            handle.close()
    overcue_flac_pack._PAGE_CACHE = None
    with ThreadPoolExecutor(max_workers=overcue_flac_pack._worker_count()) as pool:
        pages = {name: overcue_flac_pack.pack(raw[name], output / f'stem-{name}.s16le.pgz', RATE, verify=True, pool=pool, level=level)
                 for name in STEMS}
    for name in STEMS:
        if pages[name]['sha256'] != digests[name].hexdigest():
            raise ValueError(f'{name}: audio changed while it was packed')
        pages[name]['bytes'] = (output / f'stem-{name}.s16le.pgz').stat().st_size
    for name in ('bass', 'inst'):
        raw[name].unlink()  # the waveforms are drawn from the other three
    result = {'format': 'xz-raw4-render/1', 'frames': frames, 'sample_rate': RATE, 'channels': 2, 'flac_level': level,
              'headroom_gain': 1.0, 'sums_to_source': True, 'stems': pages,
              'roles': {name: {'file': raw[name].name, 'sha256': digests[name].hexdigest()} for name in ('drums', 'harmonics', 'vocal')}}
    (output / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    return result


def _gain(text):
    return None if text == 'pcm' else float(text)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--mix', required=True, type=Path)
    for name in STEMS[:3]:
        parser.add_argument('--' + name, required=True, type=Path)
        parser.add_argument(f'--{name}-gain', default=None, type=_gain, help='inference gain, or "pcm" for plain audio')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--level', type=int, choices=range(9), default=FLAC_LEVEL)
    args = parser.parse_args(argv)
    render(args.mix, {name: (getattr(args, name), getattr(args, name + '_gain')) for name in STEMS[:3]}, args.output, args.level)
    print(json.dumps({'status': 'complete', 'result': str(args.output / 'result.json')}))
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError, EOFError, wave.Error) as error:
        print(json.dumps({'status': 'failed', 'error': str(error)}), file=sys.stderr)
        raise SystemExit(1)
