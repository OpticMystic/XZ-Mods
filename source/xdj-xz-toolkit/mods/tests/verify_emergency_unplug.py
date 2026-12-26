#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A stick pulled under a playing DECK 3/4: the last four beats loop from memory (EXTRA_DECKS.md, Emergency Loop).

  1. test_emergency_unplug.c  the real decks 3/4 and RAM copies over a fake transport that keeps every sample
  2. test_unplug_route.c      who is asked what: usb_release.c and extra_decks.c, a pull against USB STOP and EJECT
  3. mutants                  each part of the change taken out again must fail 1 or 2 (skipped with --sanitizer thread)

    python3 verify_emergency_unplug.py [--out DIR] [--sanitizer address,undefined|thread]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
from pathlib import Path
import platform
import struct
import subprocess
import sys
import tempfile
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
UNITS = ["ram/budget.c", "ram/cache.c", "ram/file.c", "ram/extra.c", "audio/stem_media.c", "audio/stem_mp3.c",
         "audio/stem_decode.c", "tests/ram_player_engine.c", "key/keyshift.c", "key/music.c", "key/control.c",
         "deck_select.c", "anlz_extra.c", "shell_analysis.c", "ui/layered_wave_source.c", "ui/layered_wave.c",
         "tests/test_emergency_unplug.c"]
PLAYER, DECKS, RELEASE = "extra_player.c", "extra_decks.c", "usb_release.c"
# (what is taken out, file, text, replacement)
MUTANTS = [
    ("a pull unloads the deck", PLAYER, "  if(!g->pulled)return 0;\n", "  return 0;\n"),
    ("the loop is unloaded when the pull is reported after a failed read", PLAYER, " if(!d->emergency.active){\n  if(!g->pulled)return 0;",
     " if(d->emergency.active)return 0;\n {\n  if(!g->pulled)return 0;"),
    ("USB STOP loops too", PLAYER, "  if(!g->pulled)return 0;\n", ""),
    ("the loop starts with a flush", PLAYER, " d->pos=d->loop.in<<32;d->pending=0; /* a", " jump(d,d->loop.in,d->heard_at); /* a"),
    ("a block that was not accepted is kept", PLAYER, "d->pos=d->loop.in<<32;d->pending=0; /* a", "d->pos=d->loop.in<<32;if(!d->pending)d->pending=1; /* a"),
    ("a side nudge sets the loop's length", PLAYER, " double rate=nominal(d);uint64_t source_length", " double rate=speed(d,p->env.now_ms());uint64_t source_length"),
    ("no loop out of a loop at the track start", PLAYER, "if(rate<=0||!source_length||source_length>d->r->frames)return 0;",
     "if(rate<=0||!source_length||d->emergency.after<source_length)return 0;"),
    ("the track's file stays open", PLAYER, " retire_reader(p,d);\n if(!g->pulled)cancel_and_drain_loader(p,d);\n", ""),
    ("a whole RAM copy is not asked for", PLAYER, "  if(copy.retained_assets&XZ_RAM_AUDIO)return 0;\n", ""),
    ("less than four beats loop", PLAYER, "||frames>d->emergency.count)return 0;\n unsigned length=(unsigned)llround(frames);if(!length||length>d->emergency.count)return 0;",
     ")return 0;\n unsigned length=(unsigned)llround(frames);"),
    ("PLAY goes on from the queue's end", PLAYER, "  d->emergency.read=(unsigned)((frame-d->loop.in)*d->emergency.length/(d->loop.out-d->loop.in));\n", "  ;\n"),
    ("the decks are not told of a pull", DECKS, " int pulled=xz_xp_stick_pulled&&", " int pulled=0&&xz_xp_stick_pulled&&"),
    ("an eject counts as a pull", RELEASE, "ask_stick(slot, XZ_UR_PART_OTHER, 0, stick);", "ask_stick(slot, XZ_UR_PART_OTHER, 1, stick);"),
    ("the port's unmount of pulled sticks counts as USB STOP", RELEASE, "{ board.pulled = pulled; xz_ur_board_ask(&board, slot, now); }", "xz_ur_board_ask(&board, slot, now);"),
]


def flags(root: Path, sanitizer: str) -> list[str]:
    return ["gcc", "-std=gnu11", "-O1", "-g", "-UNDEBUG", "-pthread", "-ffunction-sections", "-fdata-sections",
            "-fsanitize=" + sanitizer, "-fno-sanitize-recover=all", "-Wall", "-Wextra", "-Werror",
            "-Wno-misleading-indentation", "-Wno-format-truncation", "-Wno-unused-function", "-Wno-unused-parameter",
            "-DXZ_XP_TEST_RENDER_HOOK", "-I" + str(root), "-I" + str(root / "audio"), "-I" + str(root / "ram")]


def compile_all(out: Path, root: Path, sanitizer: str, units: list[str]) -> dict[str, str]:
    out.mkdir(parents=True, exist_ok=True)

    def one(unit: str) -> tuple[str, str]:
        target = out / (unit.replace("/", "_") + ".o")
        extra = ["-Dopen=xz_test_open"] if unit == RELEASE else []
        # The route test links two functions of extra_decks.c; the rest of that file is not part of it.
        subprocess.run([*flags(root, sanitizer), *extra, "-c", str(root / unit), "-o", str(target)], check=True)
        return unit, str(target)

    with ThreadPoolExecutor(max_workers=6) as pool:
        return dict(pool.map(one, units))


def link(out: Path, name: str, sanitizer: str, objects: list[str]) -> Path:
    binary = out / name
    subprocess.run(["gcc", "-pthread", "-fsanitize=" + sanitizer, "-Wl,--gc-sections", *objects, "-lm", "-o", str(binary)], check=True)
    return binary


def run(sanitizer: str, *command, quiet: bool = False) -> str:
    fixed = ["setarch", platform.machine(), "-R"] if sanitizer == "thread" else []
    done = subprocess.run([*fixed, *map(str, command)], timeout=900, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    said = done.stdout.decode(errors="replace")
    if not quiet:
        print(said, end="")
        if done.returncode:
            raise SystemExit(f"FAIL {Path(command[0]).name}: exit {done.returncode}")
    return said if done.returncode else ""


def chirp(path: Path) -> None:
    """14 s in which no two places sound the same: the loop's position can be read from its samples."""
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, 44100, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", round(12000 * math.sin(2 * math.pi * (220 * t + 35 * t * t))),
                                           round(10000 * math.sin(2 * math.pi * (337 * t + 11 * t * t))))
                               for t in (n / 44100 for n in range(44100 * 14))))


def fixture(out: Path, name: str) -> Path:
    folder = out / name
    (folder / "anlz").mkdir(parents=True)
    return folder


def mutated_tree(tree: Path, name: str, content: bytes) -> None:
    """The sources again by links, with one file changed. tests/ is a real folder: its files include "../extra_player.c"."""
    (tree / "tests").mkdir(parents=True)
    for entry in ROOT.iterdir():
        if entry.name not in (name, "tests"):
            (tree / entry.name).symlink_to(entry)
    for unit in ("ram_player_engine.c", "test_unplug_route.c"):
        (tree / "tests" / unit).symlink_to(ROOT / "tests" / unit)
    (tree / name).write_bytes(content)


def mutants(out: Path, objects: dict[str, str], wav: Path) -> None:
    sanitizer = "address,undefined"

    def one(item: tuple[int, tuple[str, str, str, str]]) -> tuple[str, str]:
        number, (what, name, text, other) = item
        original = (ROOT / name).read_bytes()
        assert original.count(text.encode()) == 1, f"mutant '{what}': its text is in {name} {original.count(text.encode())} times"
        folder = out / f"mutant{number}"
        tree = folder / "tree"
        mutated_tree(tree, name, original.replace(text.encode(), other.encode()))
        if name == PLAYER:
            changed = {**objects, **compile_all(folder, tree, sanitizer, ["tests/ram_player_engine.c"])}
            binary = link(folder, "test", sanitizer, [changed[u] for u in UNITS])
            return what, run(sanitizer, binary, fixture(folder, "work"), wav, quiet=True)
        built = compile_all(folder, tree, sanitizer, [RELEASE, "tests/test_unplug_route.c"])
        return what, run(sanitizer, link(folder, "test", sanitizer, list(built.values())), quiet=True)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for what, said in pool.map(one, enumerate(MUTANTS)):
            if "Assertion" not in said:  # it has to fail a check, not to crash or fail to start
                raise SystemExit(f"FAIL mutant survived: {what}\n{said[-2000:]}")
            print(f"PASS mutant fails: {what}", flush=True)


def suite(out: Path, sanitizer: str) -> None:
    wav = out / "chirp.wav"
    chirp(wav)
    objects = compile_all(out / "player", ROOT, sanitizer, UNITS)
    binary = link(out / "player", "test-emergency-unplug", sanitizer, [objects[u] for u in UNITS])
    run(sanitizer, binary, fixture(out, "work"), wav, *(["threads"] if sanitizer == "thread" else []))
    route = compile_all(out / "route", ROOT, sanitizer, [RELEASE, "tests/test_unplug_route.c"])
    run(sanitizer, link(out / "route", "test-unplug-route", sanitizer, list(route.values())))
    if sanitizer != "thread":
        mutants(out, objects, wav)
    print("PASS verify_emergency_unplug")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path)
    p.add_argument("--sanitizer", default="address,undefined")
    a = p.parse_args()
    if a.out:
        a.out.resolve().mkdir(parents=True)
        suite(a.out.resolve(), a.sanitizer)
    else:
        with tempfile.TemporaryDirectory(prefix="xz-emergency-") as tmp:
            suite(Path(tmp), a.sanitizer)


if __name__ == "__main__":
    main()
