"""The ARM GCC audio objects of build.py against the software-float builds they replaced, under qemu-arm.

FLAC, WAV and AIFF decoding (dr_flac's NEON and the VFP conversions), the stem mix and the DECK 3/4 packing must give the same
bytes. dr_mp3's NEON synthesis rounds its 16-bit output another way than its scalar code: the same number of frames,
the same positions, and no sample further off than MP3_LSB.
Needs zig, arm-linux-gnueabi-gcc, qemu-arm and ffmpeg. It measures no speed: qemu says nothing about a Cortex-A9.
"""
import array
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
MODS = HERE.parent
MP3_LSB = 1
SKIP_EXIT = 77

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--zig", default=shutil.which("zig"))
args = parser.parse_args()
missing = [n for n in ("arm-linux-gnueabi-gcc", "qemu-arm", "ffmpeg") if not shutil.which(n)] + ([] if args.zig else ["zig"])
if missing:
    print("SKIPPED: needs " + ", ".join(missing))
    sys.exit(SKIP_EXIT)
sys.path.insert(0, str(MODS))
from build import AUDIO_OBJECTS, build_audio_neon  # noqa: E402

ZIG = [args.zig, "cc", "-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9", "-O2", "-std=c11", "-fPIC",
       "-fvisibility=hidden", "-I" + str(MODS), "-c"]
VFP = ["-mfloat-abi=softfp", "-mfpu=vfpv3"]


def run(command, **options):
    return subprocess.run([str(c) for c in command], check=True, **options)


def fixtures(root):
    """Ten seconds of a sweep and noise in every sample format, FLAC in each stereo mode, and MP3 at several rates."""
    source = ("aevalsrc=0.6*sin(2*PI*(80+400*t)*t)+0.35*random(0)-0.17|0.7*sin(2*PI*(60+300*t)*t)-0.3*random(1)+0.15"
              ":s={rate}:d=10")
    media, mp3 = {}, {}
    for depth, codec in (("s16", "s16"), ("s24", "s32")):
        for mode in ("indep", "left_side", "right_side", "mid_side"):
            media[f"{depth}-{mode}.flac"] = (44100, ["-c:a", "flac", "-sample_fmt", codec, "-ch_mode", mode])
    for codec in ("pcm_s16le", "pcm_s24le", "pcm_s32le", "pcm_f32le", "pcm_f64le", "pcm_u8"):
        media[codec + ".wav"] = (44100, ["-c:a", codec])
    media["s16-96k.flac"] = (96000, ["-c:a", "flac"])
    media["s16.aiff"] = (44100, ["-c:a", "pcm_s16be"])
    mp3["320.mp3"] = (44100, ["-c:a", "libmp3lame", "-b:a", "320k"])
    mp3["128-joint.mp3"] = (44100, ["-c:a", "libmp3lame", "-b:a", "128k", "-joint_stereo", "1"])
    mp3["vbr-48k.mp3"] = (48000, ["-c:a", "libmp3lame", "-q:a", "2"])
    for name, (rate, options) in {**media, **mp3}.items():
        run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", source.format(rate=rate), *options, root / name])
    return list(media), list(mp3)


with tempfile.TemporaryDirectory(prefix="xz-audio-objects-") as temporary:
    root = Path(temporary)
    with ThreadPoolExecutor(4) as pool:
        made = pool.submit(fixtures, root)
        sources = {"decode": "audio/stem_decode.c", "mix": "audio/stem_mix.c", "pack": "tests/test_audio_pack.c"}
        zig = [(MODS / source, root / f"soft-{name}.o", []) for name, source in sources.items()]
        zig += [(HERE / "test_audio_objects.c", root / "driver.o", []),
                (MODS / "audio/stem_media.c", root / "media.o", VFP)]
        jobs = [pool.submit(run, [*ZIG, *flags, source, "-o", target]) for source, target, flags in zig]
        # The previous MP3 object: ARM GCC, scalar VFP.
        jobs.append(pool.submit(run, ["arm-linux-gnueabi-gcc", "-mcpu=cortex-a9", "-marm", *VFP, "-O2", "-std=c11", "-fPIC",
                                      "-fvisibility=hidden", "-ffp-contract=off", "-c", MODS / "audio/stem_mp3.c",
                                      "-o", root / "soft-mp3.o"]))
        for name in ("mp3", "decode", "mix", "pack"):
            options = dict(AUDIO_OBJECTS["transport" if name == "pack" else name])
            options.update(target_name=f"hard-{name}.o")
            if name == "pack":
                options.update(name=sources["pack"])
            jobs.append(pool.submit(build_audio_neon, root, None, "", **options))
        for job in jobs:
            job.result()
        exact, mp3 = made.result()
        for kind in ("soft", "hard"):
            run(["arm-linux-gnueabi-gcc", root / "driver.o", root / "media.o",
                 *(root / f"{kind}-{name}.o" for name in ("mp3", "decode", "mix", "pack")),
                 "-pthread", "-lm", "-o", root / kind])

        def compare(label, *arguments):
            outputs = []
            for kind in ("soft", "hard"):
                output = root / f"{label}.{kind}"
                run(["qemu-arm", "-cpu", "cortex-a9", "-L", "/usr/arm-linux-gnueabi", root / kind, output, *arguments])
                outputs.append(output.read_bytes())
                output.unlink()
            assert len(outputs[0]) == len(outputs[1]) > 1000, f"{label}: {len(outputs[0])} and {len(outputs[1])} bytes"
            return label, outputs

        checks = [pool.submit(compare, name, "media", root / name, 0) for name in exact]
        checks += [pool.submit(compare, "stems", "stems", root / "s16-mid_side.flac", root / "pcm_s16le.wav"),
                   pool.submit(compare, "stems-24", "stems", root / "s24-left_side.flac", root / "pcm_f32le.wav"),
                   pool.submit(compare, "mix", "mix"), pool.submit(compare, "pack", "pack")]
        for check in checks:
            label, (soft, hard) = check.result()
            assert soft == hard, f"{label}: the shipped object's samples differ from the software-float build"
            print(f"same bytes: {label} ({len(soft)})")
        checks = [pool.submit(compare, f"{name}-{grid}", "media", root / name, grid) for name in mp3 for grid in (0, 1, 2)]
        for check in checks:
            label, (soft, hard) = check.result()
            assert soft[:8] == hard[:8], f"{label}: frame counts differ"
            a, b = array.array("f", soft[8:]), array.array("f", hard[8:])
            worst = max(abs(x - y) for x, y in zip(a, b)) * 32768
            moved = sum(x != y for x, y in zip(a, b))
            assert worst <= MP3_LSB, f"{label}: a sample is {worst} LSB off the scalar decoder"
            print(f"{label}: {moved} of {len(a)} samples differ, by at most {worst:g} LSB of 16 bits")
print("PASS audio objects: FLAC, WAV, AIFF, stem mix and DECK 3/4 packing bit-exact; MP3 within "
      f"{MP3_LSB} LSB on the same timeline (qemu-arm; speed not measured)")
