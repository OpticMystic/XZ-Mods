# SPDX-License-Identifier: MIT
"""Encode a track's drums, other, vocals and bass as the four Ogg Vorbis files the XDJ-XZ mutes one by one.

Run in the managed import environment with ``python -I four_stem_pack.py``. Input is the 44.1 kHz mix and
three separated parts in inference.encode_part's convention (stored PCM = true * gain * 32767). Drums are
the mix minus the other three, as in overcue_roles.py, so the four always add up to the track. Every sample
stays at its own position: no resampling, no trimming, no padding. four_stems.py writes the result to the USB.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import sys
import wave

import numpy as np
import soundfile as sf

RATE = 44100
# Order of the player's reader (mods/audio/foreign_stems.c): role 0 drums, 1 other, 2 vocals, 3 bass.
ROLES = ("drums", "other", "vocals", "bass")
MAX_FRAMES = (4096 * 131072 // 4) * 147 // 320  # The separation and import stages stop at the same length.
BLOCK = 65536  # libsndfile's Vorbis encoder is fed in blocks: one very large write overflows its stack.
QUALITY = 0.8  # Vorbis -q8, about 256 kbit/s for a full mix and much less for one part.
PEAK = 0.999
# A decoded set must still add up to the track. This catches a shifted, truncated or swapped file, not codec loss,
# which is measured far below it; quiet tracks are judged on the absolute level of what is left.
MIN_SUM_SNR_DB = 15.0
QUIET_ERROR_DB = -60.0


class Source:
    """One 44.1 kHz stereo 16-bit WAV read in step with the others."""

    def __init__(self, path, gain=None):
        self.name = Path(path).name
        self.wave = wave.open(str(path), "rb")
        layout = (self.wave.getnchannels(), self.wave.getsampwidth(), self.wave.getframerate(), self.wave.getcomptype())
        self.frames = self.wave.getnframes()
        if layout != (2, 2, RATE, "NONE"):
            raise ValueError(f"{self.name}: expected uncompressed stereo PCM16 WAV at 44100 Hz")
        if gain is not None and not (math.isfinite(gain) and gain > 0):
            raise ValueError("Stem gains must be finite and positive")
        self.scale = np.float32(1 / 32768 if gain is None else 1 / (gain * 32767))

    def read(self, count):
        raw = self.wave.readframes(count)
        if len(raw) != count * 4:
            raise ValueError(f"{self.name}: WAV data is truncated")
        return np.frombuffer(raw, dtype="<i2").reshape(count, 2).astype(np.float32) * self.scale


def blocks(sources, frames):
    """The mix and its four stems, block by block, in ROLES order."""
    for source in sources.values():
        source.wave.rewind()
    for start in range(0, frames, BLOCK):
        count = min(BLOCK, frames - start)
        mix, other, vocals, bass = (sources[name].read(count) for name in ("mix", "other", "vocals", "bass"))
        yield mix, (mix - other - vocals - bass, other, vocals, bass)


def common_gain(peak):
    """One gain for the whole set, only when a stem would pass full scale. The player measures the level of the
    sum against its own decode, so a common gain changes nothing that is heard; one per stem would."""
    if not peak > PEAK:
        return 1.0
    return float(np.float32(PEAK / peak))


def decibels(error, signal):
    return 10 * math.log10(signal / error) if error > 0 and signal > 0 else math.inf if error == 0 else -math.inf


def encode(sources, frames, output, gain, quality):
    writers = [sf.SoundFile(str(output / f"{role}.ogg"), "w", samplerate=RATE, channels=2, format="OGG", subtype="VORBIS",
                            compression_level=1.0 - quality) for role in ROLES]
    try:
        for _, stems in blocks(sources, frames):
            for writer, stem in zip(writers, stems):
                writer.write(stem * np.float32(gain))
    finally:
        for writer in writers:
            writer.close()


def check(sources, frames, output, gain):
    """Decode the four files and compare them with the audio they were made from, frame by frame."""
    readers = [sf.SoundFile(str(output / f"{role}.ogg")) for role in ROLES]
    try:
        for role, reader in zip(ROLES, readers):
            if (reader.samplerate, reader.channels, reader.frames) != (RATE, 2, frames):
                raise ValueError(f"{role}.ogg does not have the track's {frames} frames")
        signal, error = np.zeros(len(ROLES) + 1), np.zeros(len(ROLES) + 1)
        for mix, stems in blocks(sources, frames):
            total = np.zeros_like(mix)
            for number, (reader, stem) in enumerate(zip(readers, stems)):
                decoded = reader.read(len(stem), dtype="float32", always_2d=True)
                if decoded.shape != stem.shape or not np.isfinite(decoded).all():
                    raise ValueError(f"{ROLES[number]}.ogg does not decode completely")
                wanted = stem * np.float32(gain)
                signal[number] += float(np.sum(wanted.astype(np.float64) ** 2))
                error[number] += float(np.sum((decoded - wanted).astype(np.float64) ** 2))
                total += decoded
            wanted = mix * np.float32(gain)
            signal[-1] += float(np.sum(wanted.astype(np.float64) ** 2))
            error[-1] += float(np.sum((total - wanted).astype(np.float64) ** 2))
    finally:
        for reader in readers:
            reader.close()
    ratio, left = decibels(error[-1], signal[-1]), decibels(1.0, error[-1] / (frames * 2)) if error[-1] else -math.inf
    if ratio < MIN_SUM_SNR_DB and left > QUIET_ERROR_DB:
        raise ValueError("The four encoded stems do not add up to the track")
    return [round(min(200.0, max(-200.0, decibels(e, s))), 1) for e, s in zip(error, signal)]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def render(mix, vocals, vocals_gain, other, other_gain, bass, bass_gain, output_dir, quality=QUALITY):
    if not 0 <= quality <= 1:
        raise ValueError("Vorbis quality must be between 0 and 1")
    output = Path(output_dir)
    output.mkdir(exist_ok=False)
    sources = {}
    try:
        for name, path, gain in (("mix", mix, None), ("other", other, other_gain), ("vocals", vocals, vocals_gain), ("bass", bass, bass_gain)):
            sources[name] = Source(path, gain)
        frames = sources["mix"].frames
        if any(source.frames != frames for source in sources.values()):
            raise ValueError("The mix and the stems must have exactly the same frame count")
        if not 0 < frames <= MAX_FRAMES:
            raise ValueError("Track is empty or longer than about 23 minutes")
        peak = max(float(np.max(np.abs(stem))) for _, stems in blocks(sources, frames) for stem in stems)
        gain = common_gain(peak)
        encode(sources, frames, output, gain, quality)
        ratios = check(sources, frames, output, gain)
        result = {"frames": frames, "sample_rate": RATE, "channels": 2, "codec": "vorbis", "quality": quality, "gain": gain,
                  "sum_snr_db": ratios[-1],
                  "stems": {role: {"file": f"{role}.ogg", "bytes": (output / f"{role}.ogg").stat().st_size,
                                   "sha256": digest(output / f"{role}.ogg"), "snr_db": ratio}
                            for role, ratio in zip(ROLES, ratios)}}
        (output / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        return result
    except BaseException:
        shutil.rmtree(output, ignore_errors=True)
        raise
    finally:
        for source in sources.values():
            source.wave.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mix", required=True, type=Path)
    for name in ("vocals", "other", "bass"):
        parser.add_argument(f"--{name}", required=True, type=Path)
        parser.add_argument(f"--{name}-gain", required=True, type=float)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--quality", type=float, default=QUALITY)
    args = parser.parse_args(argv)
    render(args.mix, args.vocals, args.vocals_gain, args.other, args.other_gain, args.bass, args.bass_gain, args.output_dir, args.quality)
    print(json.dumps({"status": "complete", "result": str(args.output_dir / "result.json")}))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (ValueError, OSError, wave.Error, sf.SoundFileError) as error:
        print(json.dumps({"status": "failed", "error": str(error)}), file=sys.stderr)
        raise SystemExit(1)
