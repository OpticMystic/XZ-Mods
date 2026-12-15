#!/usr/bin/env python3
"""Verify MODERN album artwork decoder, LRU cache, security bounds, RT locks, and ARM compilation."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "shell"))
from shell_sources import SHELL_SOURCES


def verify_zig(zig, output):
    subprocess.run([sys.executable, str(ROOT / "tests" / "verify_rt_locks.py")], check=True)
    exe = output / ("test-shell-artwork.exe" if os.name == "nt" else "test-shell-artwork")
    work = output / "art-work-zig"
    common = [str(zig.resolve()), "cc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
              "-Wno-misleading-indentation", "-UNDEBUG"]
    settings_src = ROOT / "settings.c"
    if os.name == "nt":
        # settings.c's USB mount helpers use <mntent.h> (Linux only); mirror verify_interface_settings.py on Windows.
        text = settings_src.read_text().split("static int paths(")[0]
        for header in ("<sys/stat.h>", "<unistd.h>", "<fcntl.h>", "<mntent.h>"):
            text = text.replace("#include " + header, "")
        settings_src = output / "settings-portable.c"
        settings_src.write_text(text)
    sources = [
        str(ROOT / "tests" / "test_shell_artwork.c"),
        str(ROOT / "shell_artwork.c"),
        str(settings_src),
        str(ROOT / "ui" / "beat_jump.c"),
        str(ROOT / "shell_runtime_core.c"),
        *(str(ROOT / "shell" / name) for name in SHELL_SOURCES),
    ]
    subprocess.run([*common, "-I", str(ROOT), *sources, "-pthread", "-lm", "-o", str(exe)], check=True)
    subprocess.run([str(exe), str(work)], check=True)

    arm = [str(zig.resolve()), "cc", "-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9",
           "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fPIC", "-fvisibility=hidden", "-pthread", "-c"]
    targets = [
        "shell_artwork.c",
        "shell_library.c",
        "shell_runtime.c",
        "shell_runtime_core.c",
        "shell/shell.c",
        "shell/shell_browse.c",
        "shell/shell_info.c",
        "shell/shell_settings.c",
        "shell_model.c",
        "ui_runtime.c",
        "settings.c",
    ]
    for rel in targets:
        obj = output / (rel.replace("/", "_") + ".o")
        extra = ["-mfloat-abi=softfp", "-mfpu=vfpv3", "-ffp-contract=off", "-DXZ_JOG_COUNTS_PER_REV=2048"] if rel in (
            "shell_runtime.c", "shell_runtime_core.c") else []
        subprocess.run([*arm, *extra, str(ROOT / rel), "-o", str(obj)], check=True)
    print(f"PASS ARMv7 compile check ({len(targets)} artwork objects)")


def verify_linux(output):
    subprocess.run([sys.executable, str(ROOT / "tests" / "verify_rt_locks.py")], check=True)
    binary = output / "test-shell-artwork-asan"
    work = output / "art-work-linux"
    base = ["gcc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-UNDEBUG",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    upstream = [
        ROOT / "settings.c",
        ROOT / "ui" / "beat_jump.c",
        ROOT / "shell_runtime_core.c",
        *(ROOT / "shell" / name for name in SHELL_SOURCES),
    ]
    objects = []
    # stb_image_write.h shifts left into the sign bit while encoding test fixtures.
    specs = [
        (ROOT / "tests" / "test_shell_artwork.c", ["-fno-sanitize=shift-base"]),
        (ROOT / "shell_artwork.c", []),
        *((p, ["-Wno-format-truncation"]) for p in upstream),
    ]
    for src, extra in specs:
        obj = output / (src.relative_to(ROOT).as_posix().replace("/", "_") + ".o")
        subprocess.run([*base, *extra, "-c", str(src), "-o", str(obj)], check=True)
        objects.append(str(obj))
    subprocess.run([*base, *objects, "-pthread", "-lm", "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(work)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", type=Path, help="Path to zig executable for portable test and ARMv7 compile check")
    parser.add_argument("--host-linux", action="store_true", help="Run ASan/UBSan + symlink tests on Linux gcc")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if not args.zig and not args.host_linux:
        if sys.platform.startswith("linux") and shutil.which("gcc"):
            args.host_linux = True
        else:
            parser.error("Supply --zig or --host-linux")
    if args.output:
        args.output.resolve().mkdir(parents=True, exist_ok=True)
        if args.zig:
            verify_zig(args.zig, args.output.resolve())
        if args.host_linux:
            verify_linux(args.output.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="xz-artwork-") as folder:
            out = Path(folder)
            if args.zig:
                verify_zig(args.zig, out)
            if args.host_linux:
                verify_linux(out)


if __name__ == "__main__":
    main()
