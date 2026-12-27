#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Album covers when a stick misbehaves or there are several, on the host under ASan/UBSan (or --sanitizer thread).

  1. test_artwork_worker.c  the artwork worker: failed reads, a stick swapped during a read, all ten slots
  2. test_hub_artwork.c     shell_runtime.c over a folder tree: rows, INFO, headers and jog covers of every stick, through
                            a swap, an eject and a hand-over

--mutants takes each fix out again, one at a time, and wants the tests to notice every one. The decoder, the cache limits
and the path rules are in verify_shell_artwork.py, the jog frames in verify_jog_artwork.py. Needs gcc.

    python3 verify_hub_artwork.py [--mutants] [--sanitizer address,undefined|thread]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "pdb")]
from make_fixture import make_many  # noqa: E402
from verify_hub_multi_drive import RUNTIME  # noqa: E402

UNITS = [*RUNTIME, "usb_stock.c", "shell_artwork.c"]
# Units whose own version of one function the test replaces.
RENAME = {"usb_stock.c": ["-Dxz_usb_stock_port=player_usb_stock_port"], "shell_artwork.c": ["-Dxz_shart_query=worker_shart_query"]}
WORKER, HUB = "worker", "hub"
# (test, file, text, replacement, what it brings back). Each text occurs once.
MUTANTS = [
    (WORKER, "shell_artwork.c", "slot >= XZ_SHART_SLOTS || !cookie", "slot > 1 || !cookie", "no jog cover from the third stick on"),
    (WORKER, "shell_artwork.c", "insert_neg(ctx, &req.key, rc == READ_AGAIN);", "insert_neg(ctx, &req.key, 0);", "one failed read hides a thumbnail for good"),
    (WORKER, "shell_artwork.c", "if (r == 0) break;", "if (r == 0) { close(fd); return -1; }", "a file cut short hides a thumbnail for good"),
    (WORKER, "shell_artwork.c", "again = len == READ_AGAIN && !last;", "again = 0;", "one failed read loses a jog cover"),
    (WORKER, "shell_artwork.c", "again = on_file(file_user, lane, job.cookie, len > 0 ? ctx->scratch : NULL, len > 0 ? (size_t)len : 0) && !last;",
     "(void)on_file(file_user, lane, job.cookie, len > 0 ? ctx->scratch : NULL, len > 0 ? (size_t)len : 0);", "a busy display loses a jog cover"),
    (WORKER, "shell_artwork.c", " if (epoch != ctx->slot_epoch[job.slot]) return;\n int last", " int last", "a jog cover arrives after its stick went"),
    (WORKER, "shell_artwork.c", "|| ctx->file[lane].pending ||", "||", "a retry overwrites a newer load"),
    (HUB, "shell_runtime.c", "static unsigned jog_art_purge[XZ_SHMEDIA_SLOTS];", "static unsigned jog_art_purge[2];", "a hub stick writes past the array"),
    (HUB, "shell_runtime.c", "!x->jog_content_epoch||slot<0||slot>=XZ_SHMEDIA_SLOTS||", "!x->jog_content_epoch||(slot!=0&&slot!=1)||", "no jog cover asked from the third stick on"),
    (HUB, "shell_runtime.c", "&&\n     extra.deck[i].timeline.media_generation==usb[slot].generation){", "){", "DECK 3/4 header takes the cover of the stick in its slot now"),
    (HUB, "shell_runtime.c", "return position%XZ_SHELL_BROWSE_WINDOW;", "return (position-browse.window_start)%XZ_SHELL_BROWSE_WINDOW;", "rows blank when the list scrolls under a busy cache"),
]


def compile_flags(sanitizer: str) -> list:
    return ["gcc", "-std=gnu11", "-O1", "-g", "-UNDEBUG", "-pthread", "-ffunction-sections", "-fdata-sections",
            "-fsanitize=" + sanitizer, "-fno-sanitize-recover=all", "-fno-sanitize=shift-base", "-Wall", "-Wextra", "-Werror",
            "-Wno-misleading-indentation", "-Wno-format-truncation", "-Wno-unused-function", "-Wno-sign-compare",
            "-Wno-unused-parameter", "-Wno-type-limits"]


def must(command, **options) -> str:
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, timeout=600, **options)
    if result.returncode:
        raise RuntimeError(" ".join(map(str, command[:3])) + " ...\n" + result.stdout + result.stderr[-6000:])
    return result.stdout


def run_test(binary: Path, sanitizer: str, *arguments) -> str:
    # ThreadSanitizer needs a fixed address space layout on recent kernels.
    fixed = ["setarch", platform.machine(), "-R"] if sanitizer == "thread" else []
    with tempfile.TemporaryDirectory(prefix="xza", dir="/tmp") as short:  # stock's own paths are short
        return must([*fixed, binary, short, *arguments])


def worker(source: Path, out: Path, sanitizer: str) -> str:
    must([*compile_flags(sanitizer), source / "tests/test_artwork_worker.c", "-lm", "-o", out / "worker"])
    return run_test(out / "worker", sanitizer)


def one_object(source: Path, out: Path, sanitizer: str, unit: str) -> Path:
    target = out / (unit.replace("/", "_") + ".o")
    must([*compile_flags(sanitizer), "-I", source, "-I", source / "audio", *RENAME.get(unit, []), "-c", source / unit, "-o", target])
    return target


def hub(source: Path, out: Path, sanitizer: str, objects: list, pdb: Path) -> str:
    test = one_object(source, out, sanitizer, "tests/test_hub_artwork.c")
    must([*compile_flags(sanitizer), "-Wl,--gc-sections", *objects, test, "-lm", "-o", out / "hub"])
    return run_test(out / "hub", sanitizer, pdb)


def mutant(out: Path, index: int, sanitizer: str, objects: list, pdb: Path) -> str:
    which, file, text, replacement, name = MUTANTS[index]
    folder, build = out / f"mutant{index}", out / f"mutant{index}-build"
    (folder / "tests").mkdir(parents=True)
    build.mkdir()
    for path in ROOT.iterdir():
        if path.name != "tests" and path.name != file:
            (folder / path.name).symlink_to(path)
    for test in ("test_artwork_worker.c", "test_hub_artwork.c", "test_hub_runtime.c"):
        shutil.copy(ROOT / "tests" / test, folder / "tests")
    source = (ROOT / file).read_text()
    if source.count(text) != 1:
        raise RuntimeError(f'mutant "{name}": its text is no longer in {file} exactly once')
    (folder / file).write_text(source.replace(text, replacement))
    # A mutant that does not compile proves nothing: only a failing test counts.
    test = "tests/test_artwork_worker.c" if which == WORKER else "tests/test_hub_artwork.c"
    must([*compile_flags(sanitizer), "-Wno-error", "-I", folder, "-I", folder / "audio", "-fsyntax-only", folder / test])
    try:
        worker(folder, build, sanitizer) if which == WORKER else hub(folder, build, sanitizer, objects, pdb)
    except RuntimeError as error:
        reason = next((l for l in str(error).splitlines() if "Assertion" in l or "ERROR: AddressSanitizer" in l or "runtime error" in l), None)
        if not reason:
            raise
        return f"caught mutant: {name}"
    raise RuntimeError(f"MISSED mutant: {name}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--mutants", action="store_true")
    p.add_argument("--sanitizer", default="address,undefined")
    a = p.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory(prefix="xz-hub-artwork-") as folder, ThreadPoolExecutor(6) as pool:
        out = Path(folder)
        pdb = out / "export.pdb"
        pdb.write_bytes(make_many(48, artwork=True))
        first = pool.submit(worker, ROOT, out, a.sanitizer)
        objects = list(pool.map(lambda unit: one_object(ROOT, out, a.sanitizer, unit), UNITS))
        jobs = [first, pool.submit(hub, ROOT, out, a.sanitizer, objects, pdb)]
        if a.mutants:
            jobs += [pool.submit(mutant, out, i, a.sanitizer, objects, pdb) for i in range(len(MUTANTS))]
        for job in jobs:
            try:
                print(job.result().strip(), flush=True)
            except (RuntimeError, subprocess.TimeoutExpired) as error:
                failed += 1
                print("FAIL", error, flush=True)
    if failed:
        raise SystemExit(f"{failed} failed")
    print("PASS verify_hub_artwork")


if __name__ == "__main__":
    main()
