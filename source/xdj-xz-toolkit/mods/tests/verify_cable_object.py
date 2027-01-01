"""The loopback-cable picture as build.py ships it (VFP) against software-float builds of it, under qemu-arm.

Every pixel, operation count and anchor of test_cable_object.c must be the same bytes as from
- the main link's flags, which built it before (zig 0.14 and later: a library call per float operation), and
- ARM GCC with -mfloat-abi=soft, a software-float reference whatever zig is installed (zig 0.13 makes VFP of the former).
Needs zig, arm-linux-gnueabi-gcc and qemu-arm. It measures no speed: qemu says nothing about a Cortex-A9.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

MODS = Path(__file__).resolve().parent.parent
SKIP_EXIT = 77

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--zig", default=shutil.which("zig"))
args = parser.parse_args()
missing = [n for n in ("arm-linux-gnueabi-gcc", "qemu-arm") if not shutil.which(n)] + ([] if args.zig else ["zig"])
if missing:
    print("SKIPPED: needs " + ", ".join(missing))
    sys.exit(SKIP_EXIT)
sys.path.insert(0, str(MODS))
from elftools.elf.elffile import ELFFile  # noqa: E402
from build import DISPLAY_MATH_SOURCES, SOFT_FLOAT_HELPERS, build_display_math, check_float_object  # noqa: E402

SOURCE = "ui/cable_anim.c"
GCC = ["arm-linux-gnueabi-gcc", "-marm", "-O2", "-std=c11", "-ffp-contract=off", "-I" + str(MODS)]
assert SOURCE in DISPLAY_MATH_SOURCES, "build.py no longer builds the picture with VFP"


def run(*command):
    subprocess.run([str(c) for c in command], check=True)


def software_float(path):
    with path.open("rb") as stream:
        symbols = ELFFile(stream).get_section_by_name(".symtab").iter_symbols()
        return {s.name for s in symbols if s["st_shndx"] == "SHN_UNDEF"} & SOFT_FLOAT_HELPERS


with tempfile.TemporaryDirectory(prefix="xz-cable-object-") as temporary, ThreadPoolExecutor(4) as pool:
    root = Path(temporary)
    jobs = [pool.submit(run, args.zig, "cc", "-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9", "-O2", "-std=c11", "-fPIC",
                        "-fvisibility=hidden", "-c", MODS / SOURCE, "-o", root / "before.o"),
            pool.submit(run, *GCC, "-march=armv7-a", "-mfloat-abi=soft", "-DNDEBUG", "-c", MODS / SOURCE, "-o", root / "soft.o"),
            pool.submit(run, *GCC, "-mcpu=cortex-a9", "-c", MODS / "tests/test_cable_object.c", "-o", root / "driver.o"),
            pool.submit(run, *GCC, "-mcpu=cortex-a9", "-c", MODS / "ui/ui_draw.c", "-o", root / "draw.o")]
    shipped = pool.submit(build_display_math, args.zig, root, SOURCE)
    for job in jobs:
        job.result()
    objects = {"shipped": shipped.result(), "before": root / "before.o", "soft": root / "soft.o"}
    assert "__aeabi_fmul" in software_float(objects["soft"]), "the reference is not a software-float build"
    try:
        check_float_object(objects["soft"], SOURCE, ("vmul.f",))
    except ValueError as error:
        assert "software floating point" in str(error), error
    else:
        raise AssertionError("build.py's check accepts a software-float object")

    def picture(kind):
        binary, output = root / kind, root / (kind + ".bin")
        run("arm-linux-gnueabi-gcc", root / "driver.o", objects[kind], root / "draw.o", "-lm", "-o", binary)
        run("qemu-arm", "-cpu", "cortex-a9", "-L", "/usr/arm-linux-gnueabi", binary, output)
        return output.read_bytes()

    made = dict(zip(objects, pool.map(picture, objects)))
    assert len(made["shipped"]) > 10_000_000, len(made["shipped"])
    for kind in ("before", "soft"):
        assert made[kind] == made["shipped"], f"the shipped picture differs from the {kind} build"
    before = "software float" if software_float(objects["before"]) else "VFP already: this zig predates 0.14"
print(f"same bytes: {len(made['shipped'])}, sha256 {hashlib.sha256(made['shipped']).hexdigest()}")
print(f"PASS cable object: the VFP picture is bit-exact with the main link's flags ({before}) and with ARM GCC soft-float "
      "(qemu-arm; speed not measured)")
