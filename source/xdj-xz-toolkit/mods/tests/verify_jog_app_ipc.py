"""Verify foreground USB App Jog-Wheel LCD IPC (portable protocol/state + ARMv7 compile + Linux AF_UNIX SO_PEERCRED)."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def verify_zig(zig: Path, out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    exe = out / "test-jog-app-ipc.exe"
    sources = [
        ROOT / "tests/test_jog_app_ipc.c",
        ROOT / "sdk/xz_jog_ipc_server.c",
        ROOT / "jog_display.c",
        ROOT / "jog_display_wave.c",
    ]
    subprocess.run([
        str(zig), "cc", "-std=c11", "-O1", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-fsanitize=undefined", "-fno-sanitize-recover=all",
        *map(str, sources), "-o", str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)

    neg = subprocess.run([
        str(zig), "cc", "-std=c11", "-DNDEBUG", "-c",
        str(ROOT / "tests/test_jog_app_ipc.c"), "-o", str(out / "neg.o"),
    ], capture_output=True, text=True)
    if neg.returncode == 0 or "Jog IPC acceptance requires active assertions" not in neg.stderr:
        raise RuntimeError("Missing assertion rejection in test_jog_app_ipc.c")

    arm = [
        str(zig), "cc", "-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9",
        "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fPIC", "-fvisibility=hidden", "-pthread", "-c",
    ]
    for rel in ("sdk/xz_jog_ipc_server.c", "sdk/xz_sdk_host.c", "jog_display.c", "jog_display_runtime.c"):
        obj = out / (Path(rel).name + ".o")
        subprocess.run([*arm, str(ROOT / rel), "-o", str(obj)], check=True)
    print("PASS ARMv7 compile check (4 jog app IPC objects)")


def verify_host_linux(cc: str, out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    exe = out / "test-jog-app-ipc-linux"
    sources = [
        ROOT / "tests/test_jog_app_ipc.c",
        ROOT / "sdk/xz_jog_ipc_server.c",
        ROOT / "jog_display.c",
        ROOT / "jog_display_wave.c",
    ]
    subprocess.run([
        cc, "-std=c11", "-O1", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        "-DXZ_JOG_IPC_LIVE_SOCKET=1",
        *map(str, sources), "-o", str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--zig", type=Path)
    p.add_argument("--host-linux", action="store_true")
    p.add_argument("--cc", default="gcc")
    p.add_argument("--output", type=Path)
    args = p.parse_args()
    if not args.zig and not args.host_linux:
        p.error("Pass --zig or --host-linux")
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        out_dir = args.output
        ctx = None
    else:
        ctx = tempfile.TemporaryDirectory(prefix="xz-jog-ipc-")
        out_dir = Path(ctx.name)
    try:
        if args.zig:
            verify_zig(args.zig, out_dir)
        if args.host_linux:
            verify_host_linux(args.cc, out_dir)
    finally:
        if ctx is not None:
            ctx.cleanup()


if __name__ == "__main__":
    main()
