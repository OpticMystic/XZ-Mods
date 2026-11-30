# SPDX-License-Identifier: MIT
"""Builds and tests the live stems helper.

Host (gcc in WSL, ASan and UBSan): the wire core's checks, then the real helper against the stand-in provider
on loopback. Unit (Zig): the helper as a static ARM musl binary, the wire core's checks under qemu-arm, and the
shared file's layout asserts compiled for the player's ABI. Exits non-zero on any failure."""
import argparse
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "out"
WARN = ["-Wall", "-Wextra", "-Werror"]
ARM = ["-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9", "-O2"]
DEVICE = ["-target", "arm-linux-musleabi", "-mcpu=cortex_a9", "-O2", "-static", "-s"]
SAN = "-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all"


def wsl_path(path: pathlib.Path) -> str:
    p = path.resolve()
    return "/mnt/" + p.drive[0].lower() + p.as_posix()[2:]


def wsl(distro: str, command: str, timeout: int = 900) -> subprocess.CompletedProcess:
    return subprocess.run(["wsl.exe", "-d", distro, "--", "bash", "-lc", command], capture_output=True, text=True,
                          timeout=timeout)


def find_zig(explicit):
    if explicit:
        return explicit
    found = shutil.which("zig")
    if found:
        return found
    try:
        import ziglang
    except ImportError:
        return None
    candidate = pathlib.Path(ziglang.__file__).parent / ("zig.exe" if sys.platform == "win32" else "zig")
    return str(candidate) if candidate.exists() else None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", help="Zig executable (default: PATH, then the ziglang Python package)")
    parser.add_argument("--wsl-distro", default="Ubuntu")
    parser.add_argument("--fuzz", type=int, default=300000)
    parser.add_argument("--skip-lab", action="store_true", help="skip the helper against the stand-in provider")
    parser.add_argument("--tap-as-root", action="store_true",
                        help="also run the packet tap scenario as root in the WSL distribution (loopback only)")
    args = parser.parse_args()
    OUT.mkdir(exist_ok=True)
    rows = []

    def record(name, ok, detail=""):
        rows.append((name, bool(ok), detail))
        return ok

    root = wsl_path(HERE)
    gcc = f"cd '{root}' && gcc {' '.join(WARN)}"
    host = wsl(args.wsl_distro, f"{gcc} -std=c11 {SAN} ls_proto.c tests/test_ls_proto.c -o out/test_proto")
    if record("host build: wire core checks (ASan+UBSan)", host.returncode == 0, (host.stdout + host.stderr).strip()[-400:]):
        run = wsl(args.wsl_distro, f"cd '{root}' && ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ./out/test_proto {args.fuzz}")
        print(run.stdout, end="")
        record("host: wire core checks", run.returncode == 0 and "PASS:" in run.stdout,
               run.stdout.strip().splitlines()[-1] if run.stdout.strip() else f"exit {run.returncode}")
    for flavour, flags in (("", "-O2"), ("-asan", SAN)):
        build = wsl(args.wsl_distro, f"{gcc} -std=gnu11 {flags} ls_proto.c helper/xz_livestems.c -o out/xz-livestems{flavour}")
        record(f"host build: xz-livestems{flavour}", build.returncode == 0, (build.stdout + build.stderr).strip()[-400:])
    if not args.skip_lab and all(ok for name, ok, _ in rows):
        lab = wsl(args.wsl_distro, f"cd '{root}' && timeout 600 python3 tests/verify_helper.py out/xz-livestems-asan")
        print(lab.stdout, end="")
        if lab.stderr.strip():
            print(lab.stderr, end="", file=sys.stderr)
        record("host: helper against the stand-in provider (ASan+UBSan)", lab.returncode == 0 and "PASS:" in lab.stdout,
               lab.stdout.strip().splitlines()[-1] if lab.stdout.strip() else f"exit {lab.returncode}")
        if args.tap_as_root:
            # The unit's receive path: a packet tap needs CAP_NET_RAW. Everything stays on the distribution's loopback.
            tap = subprocess.run(["wsl.exe", "-d", args.wsl_distro, "-u", "root", "--", "bash", "-lc",
                                  f"cd '{root}' && PYTHONDONTWRITEBYTECODE=1 timeout 300 python3 tests/verify_helper.py out/xz-livestems-asan --tap"],
                                 capture_output=True, text=True, timeout=400)
            print(tap.stdout, end="")
            record("host: helper through its packet tap on loopback (root in WSL)", tap.returncode == 0 and "PASS:" in tap.stdout,
                   tap.stdout.strip().splitlines()[-1] if tap.stdout.strip() else f"exit {tap.returncode}")

    zig = find_zig(args.zig)
    if record("find zig", zig is not None, zig or "not found"):
        abi = subprocess.run([zig, "cc", *ARM, *WARN, "-std=c11", "-c", str(HERE / "tests" / "test_ls_proto.c"), "-o",
                              str(OUT / "layout-arm-glibc.o")], capture_output=True, text=True)
        record("shared file layout asserts on the player's ABI (arm-linux-gnueabi)", abi.returncode == 0, abi.stderr.strip()[-400:])
        test = OUT / "test_proto_arm"
        build = subprocess.run([zig, "cc", *ARM, *WARN, "-std=c11", str(HERE / "ls_proto.c"), str(HERE / "tests" / "test_ls_proto.c"),
                                "-o", str(test)], capture_output=True, text=True)
        if record("ARM build: wire core checks (zig)", build.returncode == 0, build.stderr.strip()[-400:]):
            run = wsl(args.wsl_distro, f"qemu-arm -L /usr/arm-linux-gnueabi '{wsl_path(test)}' 20000")
            record("ARM: wire core checks under qemu-arm", run.returncode == 0 and "PASS:" in run.stdout,
                   run.stdout.strip().splitlines()[-1] if run.stdout.strip() else f"exit {run.returncode}")
        exe = OUT / "xz-livestems-arm"
        build = subprocess.run([zig, "cc", *DEVICE, *WARN, "-std=gnu11", str(HERE / "ls_proto.c"),
                                str(HERE / "helper" / "xz_livestems.c"), "-o", str(exe)], capture_output=True, text=True)
        if record("device helper build (zig, arm-linux-musleabi, static)", build.returncode == 0, build.stderr.strip()[-400:]):
            elf = wsl(args.wsl_distro, f"readelf -h -l -d '{wsl_path(exe)}'")
            text = elf.stdout
            static = "INTERP" not in text and "There is no dynamic section" in text
            arm = "Machine:                           ARM" in text and "ELF32" in text
            record("device helper is static 32-bit ARM", elf.returncode == 0 and static and arm,
                   f"size {exe.stat().st_size} bytes; static {static}; ARM ELF32 {arm}")
            q = wsl(args.wsl_distro, f"qemu-arm '{wsl_path(exe)}' --help")
            record("qemu-arm helper --help", q.returncode == 0 and q.stdout.startswith("usage: xz-livestems"),
                   f"exit {q.returncode}: {q.stdout[:40]!r}")
            md5 = wsl(args.wsl_distro, f"md5sum '{wsl_path(exe)}' | cut -d' ' -f1")
            record("device helper md5", md5.returncode == 0, md5.stdout.strip())

    print()
    width = max(len(r[0]) for r in rows)
    for name, ok, detail in rows:
        print(f"{name:<{width}}  {'PASS' if ok else 'FAIL'}  {detail}")
    failed = [r for r in rows if not r[1]]
    print("FAIL" if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
