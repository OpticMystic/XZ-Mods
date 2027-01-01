"""Stick helpers (stick_cores.c): every exFAT stick's helper process may leave core 0, not only the first one found.
Real processes under ASan/UBSan and as ARM32 under qemu, then the old rule (one helper) as a mutation that must fail."""
import argparse
import os
import subprocess
import sys
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--out", required=True, type=Path)
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
root = Path(__file__).resolve().parents[1]


def linux(path):
    s = Path(path).resolve().as_posix()
    return "/mnt/" + s[0].lower() + s[2:] if os.name == "nt" else s


def run(cwd, *args):
    prefix = ["wsl", "-d", "Ubuntu", "--cd", linux(cwd), "--exec"] if os.name == "nt" else []
    return subprocess.run([*prefix, *map(str, args)], cwd=None if os.name == "nt" else cwd, capture_output=True, text=True, timeout=120)


def build(name, compiler, *flags, source=None):
    binary = out / name
    r = run(root, compiler, "-std=c11", "-O1", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-I" + linux(root), *flags,
            linux(source or root / "tests/test_stick_cores.c"), "-o", linux(binary))
    assert r.returncode == 0, r.stdout + r.stderr
    return binary


for name, compiler, flags, runner in (
        ("host", "gcc", ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"], []),
        ("arm", "arm-linux-gnueabi-gcc", ["-march=armv7-a"], ["qemu-arm", "-L", "/usr/arm-linux-gnueabi"])):
    work = out / ("work-" + name)
    work.mkdir(exist_ok=True)
    r = run(work, *runner, linux(build(name, compiler, *flags)))
    print(name, (r.stdout + r.stderr).strip())
    if r.returncode == 77:
        sys.exit(77)
    assert r.returncode == 0, name

text = (root / "stick_cores.c").read_text(encoding="utf8")
assert text.count("#define HELPERS 16u") == 1
(out / "stick_cores_one.c").write_text(text.replace("#define HELPERS 16u", "#define HELPERS 1u"), encoding="utf8", newline="\n")
test = (root / "tests/test_stick_cores.c").read_text(encoding="utf8")
(out / "test_one.c").write_text(test.replace('"../stick_cores.c"', '"stick_cores_one.c"'), encoding="utf8", newline="\n")
work = out / "work-one"
work.mkdir(exist_ok=True)
r = run(work, linux(build("one", "gcc", source=out / "test_one.c")))
assert r.returncode == 1 and "FAIL stick 2 of 4 is still held on core 0" in r.stdout, "the one-stick rule was not caught: " + r.stdout + r.stderr
print("one helper only: caught (" + r.stdout.strip() + ")")

assert '"stick_cores.c"' in (root / "build.py").read_text(encoding="utf8"), "stick_cores.c is not linked into the runtime"
print("PASS stick helpers")
