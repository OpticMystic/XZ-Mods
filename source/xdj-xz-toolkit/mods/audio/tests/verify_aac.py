#!/usr/bin/env python3
"""AAC-LC in MP4/M4A as decks 3 and 4 play it (audio/aac_reader.h, audio/vendor/faad3).

Encodes clips with ffmpeg, adds an Apple-encoded one (fixtures/apple-aac-lc.m4a) and containers written here, then
checks the samples against ffmpeg's decoder, the stock timeline (nothing trimmed), seeking, four decks at once, refusals
and damaged files. --sanitizer address,undefined and --sanitizer thread build the reader with those sanitizers.

--rbp FILE also runs the decoder inside the player's own rbp 1.26 (yours; nothing of it is in this repository) under
qemu-arm on the same access units, and shows why decks 3/4 do not call that decoder. --arm runs the reader itself under
qemu-arm, built for the player. --media DIR adds your own .m4a files.
"""
import argparse
import concurrent.futures
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile

import numpy as np

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
RBP = "6571c40b0523954d4091a4649f8200c4c615492fc37bae7f86cc89c6289510d2"
SOURCES = [AUDIO / "stem_media.c", AUDIO / "stem_mp3.c", AUDIO / "stem_decode.c", HERE / "test_aac.c"]
WARN = ["-std=c11", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation"]
ARM = ["-mcpu=cortex-a9", "-marm", "-mfloat-abi=softfp"]
QEMU = ["qemu-arm", "-cpu", "cortex-a9"]


def run(command, **options):
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, timeout=600, **options)
    if result.returncode:
        raise SystemExit(f"FAILED ({result.returncode}): {' '.join(map(str, command))}\n{result.stdout[-2000:]}{result.stderr[-4000:]}")
    return result.stdout.strip()


# ---- containers ----
def box(kind, *parts):
    body = b"".join(parts)
    return struct.pack(">I", len(body) + 8) + kind + body


def full(kind, *parts):
    return box(kind, bytes(4), *parts)


def esds(config, kind=0x40, long_lengths=False):
    def tag(number, body):
        size = bytes([0x80, 0x80, 0x80, len(body)]) if long_lengths else bytes([len(body)])
        return bytes([number]) + size + body
    decoder = tag(4, bytes([kind, 0x15]) + bytes(11) + tag(5, config))
    return full(b"esds", tag(3, bytes(3) + decoder + tag(6, b"\2")))


def units_of(adts):
    out, at = [], 0
    while at + 7 <= len(adts):
        size = (adts[at + 3] & 3) << 11 | adts[at + 4] << 3 | adts[at + 5] >> 5
        out.append(adts[at + 7:at + size]); at += size
    return out


def mp4(units, config=b"\x12\x10", codec=b"mp4a", co64=False, large_mdat=False, quicktime=False, text_track=False,
        moov_last=False, edit=False, per_chunk=(5, 3), sample_entry=None, kind=0x40, long_lengths=False, fixed=0):
    """An MP4 with units in chunks of per_chunk[0], then per_chunk[1] for the rest, and another track's bytes between."""
    chunks, i = [], 0
    while i < len(units):
        n = per_chunk[0] if len(chunks) < 4 else per_chunk[1]
        chunks.append(units[i:i + n]); i += n
    data, starts = b"", []
    for chunk in chunks:
        data += b"\xAAgap" * 3; starts.append(len(data)); data += b"".join(chunk)
    entry = bytes(6) + b"\0\1" + struct.pack(">HHI", 1 if quicktime else 0, 0, 0) + struct.pack(">HHHHI", 2, 16, 0, 0, 44100 << 16)
    inner = esds(config, kind, long_lengths)
    entry += bytes(16) + box(b"wave", box(b"frma", b"mp4a"), inner, bytes(8)) if quicktime else inner
    runs = struct.pack(">IIII", 2 if len(chunks) > 4 else 1, 1, per_chunk[0], 1) + (struct.pack(">III", 5, per_chunk[1], 1) if len(chunks) > 4 else b"")

    def moov(base):
        offsets = b"".join(struct.pack(">Q" if co64 else ">I", base + s) for s in starts)
        stbl = box(b"stbl", full(b"stsd", struct.pack(">I", 1), sample_entry or box(codec, entry)),
                   full(b"stts", struct.pack(">III", 1, len(units), 1024)), full(b"stsc", runs),
                   full(b"stsz", struct.pack(">II", fixed, len(units)), b"" if fixed else b"".join(struct.pack(">I", len(u)) for u in units)),
                   full(b"co64" if co64 else b"stco", struct.pack(">I", len(starts)), offsets))
        sound = box(b"trak", full(b"tkhd", bytes(80)),
                    box(b"edts", full(b"elst", struct.pack(">IIIHH", 1, 44100, 2112, 1, 0))) if edit else b"",
                    box(b"mdia", full(b"mdhd", bytes(20)), full(b"hdlr", bytes(4), b"soun", bytes(13)), box(b"minf", stbl)))
        text = box(b"trak", box(b"mdia", full(b"hdlr", bytes(4), b"text", bytes(13)), box(b"minf", box(b"stbl", full(b"stsd", bytes(4)))))) if text_track else b""
        return box(b"moov", full(b"mvhd", bytes(96)), text, sound)
    ftyp = box(b"ftyp", b"qt  " if quicktime else b"M4A ", bytes(4), b"mp42")
    head = struct.pack(">I", 1) + b"mdat" + struct.pack(">Q", len(data) + 16) if large_mdat else struct.pack(">I", len(data) + 8) + b"mdat"
    if moov_last:
        return ftyp + head + data + moov(len(ftyp) + len(head))
    size = len(moov(0))
    return ftyp + moov(len(ftyp) + size + len(head)) + head + data


def sound(folder):
    """Chords, noise bursts and clicks: long and short blocks, TNS, M/S and intensity stereo in the encoded clips."""
    for rate in (32000, 44100, 48000):
        t = np.arange(3 * rate) / rate
        noise = np.random.default_rng(rate).uniform(-0.4, 0.4, (len(t), 2)) * np.exp(-50 * (t % 0.15))[:, None]
        tone = np.stack([0.3 * np.sin(2 * np.pi * 220 * t) + 0.2 * np.sin(2 * np.pi * 3301 * t) * np.exp(-14 * (t % 0.3)),
                         0.3 * np.sin(2 * np.pi * 277 * t) + 0.2 * np.sin(2 * np.pi * 5003 * t) * np.exp(-14 * (t % 0.3))], 1)
        pcm = np.clip((tone + noise) * 32000, -32768, 32767).astype("<i2")
        pcm.tofile(folder / f"{rate}.s16")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--sanitizer", default="address,undefined", help="'' for none")
    parser.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1))
    parser.add_argument("--units", type=int, default=400000, help="damaged access units")
    parser.add_argument("--files", type=int, default=4000, help="damaged files")
    parser.add_argument("--rbp", type=Path)
    parser.add_argument("--arm", action="store_true")
    parser.add_argument("--arm-cc", default="arm-linux-gnueabi-gcc")
    parser.add_argument("--media", type=Path)
    args = parser.parse_args()
    if args.rbp and hashlib.sha256(args.rbp.read_bytes()).hexdigest() != RBP:
        raise SystemExit("--rbp is not the XDJ-XZ 1.26 player")
    with tempfile.TemporaryDirectory(prefix="xz-aac-") as name:
        work = Path(name)
        pool = concurrent.futures.ThreadPoolExecutor(args.jobs)
        sanitize = [f"-fsanitize={args.sanitizer}", "-fno-sanitize-recover=all"] if args.sanitizer else []
        host = [*shlex.split(args.cc), *WARN, "-O1"]
        tail = [*SOURCES, "-pthread", "-lm", "-o"]
        wrap = "-Wl," + ",".join("--wrap=" + n for n in ("malloc", "calloc", "realloc", "free"))
        builds = [pool.submit(run, [*host, *sanitize, *tail, work / "test"])]
        if sys.platform.startswith("linux"):
            builds.append(pool.submit(run, [*host, "-DXZ_AAC_COUNT_ALLOCATIONS", wrap, *tail, work / "heap"]))
        if args.arm:
            builds.append(pool.submit(run, [args.arm_cc, "-static", *WARN, "-O2", *ARM, "-mfpu=vfpv3", *tail, work / "arm"]))
        if args.rbp:
            builds.append(pool.submit(run, [args.arm_cc, "-static", *WARN, "-O2", *ARM, "-mfpu=neon", "-Wl,-Ttext-segment=0x60000000",
                                            HERE / "aac_stock.c", "-o", work / "stock"]))

        sound(work)
        def encode(clip):
            title, rate, channels, options = clip
            run(["ffmpeg", "-v", "error", "-f", "s16le", "-ar", rate, "-ac", 2, "-i", work / f"{rate}.s16", "-ac", channels,
                 "-c:a", "aac", *options, work / f"{title}.m4a"])
        clips = [("lc44", 44100, 2, ["-b:a", "256k", "-aac_pns", "0"]), ("lc48", 48000, 2, ["-b:a", "320k", "-aac_pns", "0"]),
                 ("lc32", 32000, 2, ["-b:a", "96k", "-aac_pns", "0"]), ("low44", 44100, 2, ["-b:a", "64k", "-aac_pns", "0"]),
                 ("mono44", 44100, 1, ["-b:a", "128k", "-aac_pns", "0"]), ("noise44", 44100, 2, ["-b:a", "48k", "-aac_pns", "1"])]
        list(pool.map(encode, clips))
        files = {title: work / f"{title}.m4a" for title, *_ in clips}
        files["apple"] = HERE / "fixtures/apple-aac-lc.m4a"
        for path in sorted(args.media.glob("*.m4a")) if args.media else []:
            files["media-" + path.stem] = path
        run(["ffmpeg", "-v", "error", "-i", work / "lc44.m4a", "-c:a", "alac", work / "alac.m4a"])

        def reference(title):
            """The track's access units as raw ADTS, which carries no edit list, decoded by ffmpeg to float."""
            adts = work / f"{title}.adts"
            run(["ffmpeg", "-v", "error", "-ignore_editlist", "1", "-i", files[title], "-map", "0:a:0", "-c", "copy", "-f", "adts", adts])
            run(["ffmpeg", "-v", "error", "-i", adts, "-f", "f32le", work / f"{title}.f32"])
        list(pool.map(reference, files))
        units = units_of((work / "lc44.adts").read_bytes())

        # The same units in every container shape must be the same samples.
        shapes = {"plain": {}, "co64": {"co64": True, "large_mdat": True}, "quicktime": {"quicktime": True}, "moov-last": {"moov_last": True},
                  "text-first": {"text_track": True}, "edit-list": {"edit": True}, "long-lengths": {"long_lengths": True, "kind": 0x67},
                  "one-per-chunk": {"per_chunk": (1, 1)}}
        for shape, options in shapes.items():
            (work / f"shape-{shape}.m4a").write_bytes(mp4(units, **options))
        cut = mp4(units)
        (work / "cut.m4a").write_bytes(cut[:len(cut) * 2 // 3])
        refusals = {
            "he-aac": {"he": mp4(units, bytes.fromhex("2b920800")),         # AOT 5 around AAC-LC
                       "he-v2": mp4(units, bytes.fromhex("eb920800")),      # AOT 29
                       "he-sync": mp4(units, bytes.fromhex("139056e5a0"))},   # backward-compatible signalling, 22.05 to 44.1 kHz
            "alac": {"alac": (work / "alac.m4a").read_bytes()},
            "type": {"main": mp4(units, b"\x0a\x10"), "low-rate": mp4(units, b"\x13\x90"), "surround": mp4(units, b"\x12\x30"),
                     "960": mp4(units, b"\x12\x14"), "protected": mp4(units, codec=b"enca"), "mp3-in-mp4": mp4(units, kind=0x6b),
                     "adts": (work / "lc44.adts").read_bytes(),
                     "adts-id3": b"ID3\4\0\0" + bytes([0, 0, 1, 2]) + bytes(130) + (work / "lc44.adts").read_bytes()},
            "unreadable": {"no-moov": cut[:24], "empty": mp4([]), "ftyp-only": box(b"ftyp", b"M4A "), "tiny": b"\0\0\0\x20ftyp",
                           "giant-unit": mp4([bytes(9000)] + units), "count-past-table": mp4(units).replace(
                               b"stsz" + bytes(8) + struct.pack(">I", len(units)), b"stsz" + bytes(8) + struct.pack(">I", 1 << 19)),
                           "count-past-limit": mp4(units, fixed=1).replace(
                               b"stsz" + bytes(4) + struct.pack(">II", 1, len(units)), b"stsz" + bytes(4) + struct.pack(">II", 1, 1 << 31)),
                           "box-past-end": mp4(units, moov_last=True)[:-40],
                           # Chunks 1 to 4 hold no samples: the track ends there, it does not go on with the later chunks.
                           "empty-chunks": mp4(units).replace(struct.pack(">IIII", 2, 1, 5, 1), struct.pack(">IIII", 2, 1, 0, 1))},
        }
        for reason, cases in refusals.items():
            for title, data in cases.items():
                (work / f"no-{reason}-{title}").write_bytes(data)
        for build in builds:
            build.result()
        test = [work / "test"]

        def samples(command, title, path):
            out = work / f"{title}.pcm"
            run([*command, "pcm", path, out])
            return np.fromfile(out, "<i2").astype(np.float64)

        def compare(title):
            ours = samples(test, title, files[title])
            theirs = np.fromfile(work / f"{title}.f32", "<f4").astype(np.float64) * 32768
            if title == "mono44" or title.startswith("media-") and len(ours) == 2 * len(theirs):
                assert (ours[::2] == ours[1::2]).all(); theirs = np.repeat(theirs, 2)
            assert len(ours) == len(theirs), (title, len(ours), len(theirs))
            worst = np.abs(ours - np.clip(theirs, -32768, 32767)).max()
            assert title == "noise44" or title.startswith("media-") or worst < 0.55, (title, worst)
            line = f"{title}: {len(ours) // 2} frames, ffmpeg within {worst:.3f} LSB"
            if args.arm:
                arm = np.abs(samples([*QEMU, work / "arm"], title + "-arm", files[title]) - ours).max()
                assert arm <= 1, (title, arm); line += f", ARM within {arm:.0f}"
            if args.rbp:
                run([*QEMU, work / "stock", "pcm", args.rbp, work / f"{title}.adts", work / f"{title}.stock"])
                stock = np.fromfile(work / f"{title}.stock", "<i2").astype(np.float64)
                assert len(stock) == len(ours), (title, len(stock), len(ours))
                gap = np.abs(stock - ours)
                # At 64 kbit/s the stock TNS filter leaves the standard (and ffmpeg) in a few frames, 55 dB down or lower.
                ratio = 10 * np.log10((ours ** 2).sum() / max((gap ** 2).sum(), 1))
                assert title == "noise44" or title.startswith("media-") or ratio > 50 and (title == "low44" or gap.max() <= 1), (title, gap.max(), ratio)
                line += f", decks 1/2's decoder within {gap.max():.0f} LSB ({ratio:.0f} dB), no offset"
            # Noise substitution is random by design, so only that clip's seeks may differ from its first pass.
            run([*test, "seek", files[title], *(["2"] if title == "noise44" or title.startswith("media-") else [])])
            return line

        def shape(title):
            assert (samples(test, "shape-" + title, work / f"shape-{title}.m4a") == plain).all(), title

        for line in pool.map(compare, files):
            print("PASS", line, flush=True)
        plain = np.fromfile(work / "lc44.pcm", "<i2").astype(np.float64)
        list(pool.map(shape, shapes))
        kept = samples(test, "cut", work / "cut.m4a")
        assert 0 < len(kept) < len(plain) and (kept == plain[:len(kept)]).all()
        print(f"PASS {len(shapes)} container shapes give the same samples; a file cut short plays what it has "
              f"({len(kept) // 2} of {len(plain) // 2} frames)", flush=True)

        clicks = np.zeros((44100, 2), "<i2"); clicks[22050] = 32000
        clicks.tofile(work / "click.s16")
        run(["ffmpeg", "-v", "error", "-f", "s16le", "-ar", 44100, "-ac", 2, "-i", work / "click.s16", "-c:a", "aac", "-b:a", "256k", work / "click.m4a"])
        heard = int(np.abs(samples(test, "click", work / "click.m4a")[::2]).argmax())
        assert heard == 22050 + 1024, heard
        print("PASS the encoder's delay (1024 frames in ffmpeg's files) stays in, as the stock player keeps it", flush=True)

        count = 0
        for reason, cases in refusals.items():
            for title in cases:
                run([*test, "refuse", reason, work / f"no-{reason}-{title}"]); count += 1
        print(f"PASS {count} files refused with their reason", flush=True)

        share = max(2, args.jobs // 2)
        jobs = [[*test, "regress", files["lc44"], work / "lc44.adts"],
                [*test, "decks", *(files[t] for t in ("lc44", "apple", "lc48", "mono44"))], [*test, "race", files["apple"]]]
        if (work / "heap").exists():
            jobs.append([work / "heap", "quiet", files["apple"]])
        jobs += [[*test, "frames", work / f"{('lc44', 'low44')[n % 2]}.adts", n + 1, args.units // share] for n in range(share)]
        jobs += [[*test, "fuzz", (files["apple"], work / "shape-co64.m4a", files["mono44"])[n % 3], n + 1, args.files // share] for n in range(share)]
        if args.arm:
            jobs.append([*QEMU, work / "arm", "frames", work / "lc44.adts", 99, args.units // 8])
        if args.rbp:
            jobs += [[*QEMU, work / "stock", "guard", args.rbp, 1, 2000000], [*QEMU, work / "stock", "swapped", args.rbp, 1, 400000]]
        for command, output in zip(jobs, pool.map(run, jobs)):
            print("stock decoder: " + output if str(work / "stock") in map(str, command) else output, flush=True)
    print("PASS AAC-LC in MP4/M4A" + (f" ({args.sanitizer} sanitizer)" if args.sanitizer else ""))


if __name__ == "__main__":
    main()
