#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Several sticks behind USB hubs, on the host under ASan/UBSan (or --sanitizer thread for the parts with threads).

  1. test_usb_stock.c        what stock says it works from, and the one notice that hands a port to another stick
  2. test_hub_multi_drive.c  the gate in every hub mode, the drive table, the SOURCE picker with EJECT, stems, cue saves
  3. test_hub_runtime.c      shell_runtime.c: stock's stick, decks 1/2 refusals, a pulled stick, the hand-over, EJECT
  4. test_hub_extra_decks.c  the real decks 3/4 and RAM copies: a sibling plays on; each file format from sources 3 up

usb_release.c's eject policy is in test_usb_release.c (verify_usb_stop_holders.py), the bridge in
vendor/tools/xz_quad/verify_binding.py. Needs gcc; ffmpeg encodes the formats of part 4 (without it: WAV only).

    python3 verify_hub_multi_drive.py [--out DIR] [--sanitizer address,undefined|thread]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "shell"), str(ROOT / "pdb")]
from make_fixture import make  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402

SHELL = ["shell/" + name for name in SHELL_SOURCES]
WAVES = ["ui/layered_wave_source.c", "ui/layered_wave.c"]
MULTI = ["shell_runtime_core.c", "shell_analysis.c", "extra_cue_store.c", "usb_release.c", "audio/overcue_file.c",
         "audio/stem_decode.c", "audio/stem_media.c", "audio/stem_mp3.c", "audio/vendor/sha256/sha256.c",
         "audio/vendor/miniz/miniz_tinfl.c", *WAVES, *SHELL]
RUNTIME = ["shell_runtime_core.c", "shell_library.c", "usb_folders.c", "usb_file_info.c", "shell_playlists.c",
           "shell_mysettings.c", "my_settings.c", "shell_analysis.c", "shell_utility.c", "pdb/pdb.c", "onelib/onelib.c",
           "onelib/onelib_crypto.c", *WAVES, *SHELL]
DECKS = ["ram/budget.c", "ram/cache.c", "ram/file.c", "ram/extra.c", "audio/stem_media.c", "audio/stem_mp3.c",
         "audio/stem_decode.c", "tests/ram_player_engine.c", "key/keyshift.c", "key/music.c", "key/control.c",
         "deck_select.c", "anlz_extra.c", "shell_analysis.c", *WAVES]


# Units whose own version of one function the test replaces.
RENAME = {("runtime", "usb_stock.c"): ["-Dxz_usb_stock_port=player_usb_stock_port"]}


def build(out: Path, name: str, sanitizer: str, test: str, units: list[str], extra: list[str]) -> Path:
    folder = out / name
    folder.mkdir()
    common = ["gcc", "-std=gnu11", "-O1", "-g", "-UNDEBUG", "-pthread", "-ffunction-sections", "-fdata-sections",
              "-fsanitize=" + sanitizer, "-fno-sanitize-recover=all", "-Wall", "-Wextra", "-Werror",
              "-Wno-misleading-indentation", "-Wno-format-truncation", "-Wno-unused-function", "-Wno-sign-compare",
              "-Wno-unused-parameter", "-Wno-type-limits",
              "-I" + str(ROOT), "-I" + str(ROOT / "audio"), "-I" + str(ROOT / "ram"), *extra]

    def one(unit: str) -> str:
        target = folder / (unit.replace("/", "_") + ".o")
        subprocess.run([*common, *RENAME.get((name, unit), []), "-c", str(ROOT / unit), "-o", str(target)], check=True)
        return str(target)

    with ThreadPoolExecutor(max_workers=6) as pool:
        objects = list(pool.map(one, [*units, "tests/" + test]))
    binary = folder / "test"
    subprocess.run([*common, "-Wl,--gc-sections", *objects, "-lm", "-o", str(binary)], check=True)
    return binary


def run(sanitizer: str, *command) -> None:
    # ThreadSanitizer needs a fixed address space layout on recent kernels.
    fixed = ["setarch", platform.machine(), "-R"] if sanitizer == "thread" else []
    subprocess.run([*fixed, *map(str, command)], check=True, timeout=600)


def tone(path: Path) -> None:
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, 44100, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", round(12000 * math.sin(2 * math.pi * (220 * t + 25 * t * t))),
                                           round(10000 * math.sin(2 * math.pi * 337 * t)))
                               for t in (n / 44100 for n in range(44100 * 8))))


def formats(folder: Path, wav: Path) -> list[Path]:
    folder.mkdir()
    files = [folder / "track.wav"]
    shutil.copyfile(wav, files[0])
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        print("no ffmpeg: sources 3 up are checked with WAV only")
        return files
    codecs = [("track.mp3", ["libmp3lame", "-b:a", "192k"]), ("track.flac", ["flac"]), ("track.aiff", ["pcm_s16be"])]
    if (ROOT / "audio/aac_reader.h").exists():  # AAC-LC on decks 3 and 4 is a change of its own
        codecs.append(("track.m4a", ["aac", "-b:a", "192k"]))
    for name, codec in codecs:
        subprocess.run([ffmpeg, "-y", "-v", "error", "-i", str(wav), "-c:a", *codec, str(folder / name)], check=True)
        files.append(folder / name)
    return files


def suite(out: Path, sanitizer: str) -> None:
    run(sanitizer, build(out, "stock", sanitizer, "test_usb_stock.c", ["usb_stock.c"], []))
    if sanitizer != "thread":
        run(sanitizer, build(out, "multi", sanitizer, "test_hub_multi_drive.c", MULTI, ["-DXZ_USB_RELEASE_NO_RUNTIME"]), out / "multi/work")
    # The real hand-over rule; what stock says is the test's.
    binary = build(out, "runtime", sanitizer, "test_hub_runtime.c", [*RUNTIME, "usb_stock.c"], [])
    (out / "export.pdb").write_bytes(make())
    with tempfile.TemporaryDirectory(prefix="xzh", dir="/tmp") as short:  # stock's own paths are short
        run(sanitizer, binary, short, out / "export.pdb")
    wav = out / "tone.wav"
    tone(wav)
    binary = build(out, "decks", sanitizer, "test_hub_extra_decks.c", DECKS, ["-DXZ_XP_TEST_RENDER_HOOK"])
    (out / "decks/work/anlz").mkdir(parents=True)
    run(sanitizer, binary, out / "decks/work", wav, *formats(out / "formats", wav))
    print("PASS verify_hub_multi_drive")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path)
    p.add_argument("--sanitizer", default="address,undefined")
    a = p.parse_args()
    if a.out:
        a.out.resolve().mkdir(parents=True)
        suite(a.out.resolve(), a.sanitizer)
    else:
        with tempfile.TemporaryDirectory(prefix="xz-hub-multi-drive-") as tmp:
            suite(Path(tmp), a.sanitizer)


if __name__ == "__main__":
    main()
