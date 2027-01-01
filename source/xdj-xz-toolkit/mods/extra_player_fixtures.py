"""Synthetic stereo fixtures shared by host and ARM player checks."""
import math
from pathlib import Path
import shutil
import struct
import wave


def box(kind, *parts):
    body = b"".join(parts)
    return struct.pack(">I", len(body) + 8) + kind + body


def m4a(codec, config):
    """The boxes of an M4A up to its codec: enough for a track that is refused by it."""
    decoder = bytes([4, 15 + len(config), 0x40, 0x15]) + bytes(11) + bytes([5, len(config)]) + config
    esds = box(b"esds", bytes(4), bytes([3, 3 + len(decoder), 0, 0, 0]), decoder)
    entry = bytes(6) + b"\0\1" + bytes(8) + struct.pack(">HHHHI", 2, 16, 0, 0, 44100 << 16) + esds
    stbl = box(b"stbl", box(b"stsd", bytes(4), struct.pack(">I", 1), box(codec, entry)))
    mdia = box(b"mdia", box(b"hdlr", bytes(8), b"soun", bytes(13)), box(b"minf", stbl))
    return box(b"ftyp", b"M4A ", bytes(4)) + box(b"moov", box(b"trak", mdia))


def fixtures(folder):
    shutil.copyfile(Path(__file__).resolve().parent / "audio/tests/fixtures/apple-aac-lc.m4a", folder / "aac.m4a")
    (folder / "alac.m4a").write_bytes(m4a(b"alac", b"\x12\x10"))
    (folder / "he-aac.m4a").write_bytes(m4a(b"mp4a", bytes.fromhex("2b920800")))
    (folder / "protected.m4a").write_bytes(m4a(b"enca", b"\x12\x10"))
    for rate in (44100, 48000):
        samples = [round(16384 * math.sin(2 * math.pi * 440 * n / rate)) for n in range(2 * rate)]
        with wave.open(str(folder / f"{rate}.wav"), "wb") as output:
            output.setnchannels(2); output.setsampwidth(2); output.setframerate(rate)
            output.writeframes(b"".join(struct.pack("<hh", value, value) for value in samples))
        pcm = b"".join(struct.pack(">hh", value, value) for value in samples)
        common = struct.pack(">HIHHQ", 2, 2 * rate, 16, 16383 + 15, rate << 48)
        form = b"AIFFCOMM" + struct.pack(">I", len(common)) + common + b"SSND" + struct.pack(">I", len(pcm) + 8) + b"\0" * 8 + pcm
        (folder / f"{rate}.aiff").write_bytes(b"FORM" + struct.pack(">I", len(form)) + form)
    (folder / "anlz").mkdir(exist_ok=True)
