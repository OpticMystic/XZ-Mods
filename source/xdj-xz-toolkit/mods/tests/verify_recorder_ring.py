"""MASTER REC's ring (recorder_ring.c) and the deck 1/2 gap log (stock_gap.c): stock's audio thread takes no page fault
while it records, also after the player forked. Real forks and page faults under ASan/UBSan and as ARM32 under qemu,
TSan for the concurrent write where the machine allows it, then each half of the fix removed as a mutation that must fail."""
import argparse
import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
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
    return subprocess.run([*prefix, *map(str, args)], cwd=None if os.name == "nt" else cwd, capture_output=True, text=True, timeout=240)


def case(name, compiler, flags, runner=(), source=None, arguments=()):
    work = out / ("work-" + name)
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir()
    r = run(root, compiler, "-std=c11", "-O1", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + linux(root), *flags,
            linux(source or root / "tests/test_recorder_ring.c"), "-o", linux(out / name))
    assert r.returncode == 0, r.stdout + r.stderr
    return run(work, *runner, linux(out / name), *arguments)


def mutant(name, old, new):
    text = (root / "recorder_ring.c").read_text(encoding="utf8")
    assert text.count(old) == 1, name
    folder = out / ("mutant-" + name)
    folder.mkdir(exist_ok=True)
    (folder / "recorder_ring.c").write_text(text.replace(old, new), encoding="utf8", newline="\n")
    test = (root / "tests/test_recorder_ring.c").read_text(encoding="utf8")
    test = test.replace('"../recorder_ring.c"', '"recorder_ring.c"').replace('"../stock_gap.c"', '"stock_gap.c"')
    (folder / "test.c").write_text(test, encoding="utf8", newline="\n")
    return case(name, "gcc", [], source=folder / "test.c")


with ThreadPoolExecutor(5) as pool:
    host = pool.submit(case, "host", "gcc", ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"])
    arm = pool.submit(case, "arm", "arm-linux-gnueabi-gcc", ["-march=armv7-a"], ["qemu-arm", "-L", "/usr/arm-linux-gnueabi"],
                      arguments=["emulated"])
    tsan = pool.submit(case, "tsan", "gcc", ["-fsanitize=thread"],
                       (["setarch", "-R"] if shutil.which("setarch") else []), arguments=["together"])
    untouched = pool.submit(mutant, "untouched", "(void)__atomic_compare_exchange_n(word, &value, value, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);", "(void)value;")
    forked = pool.submit(mutant, "forked", "MADV_DONTFORK);", "MADV_NORMAL);")
for name, job in (("host", host), ("arm", arm)):
    r = job.result()
    print(name, (r.stdout + r.stderr).strip())
    assert r.returncode == 0, name
r = tsan.result()
if "unexpected memory mapping" in r.stderr:
    print("tsan SKIPPED: this machine does not let it start")
else:
    # The audio thread's plain copy against the worker's exchange is the point of the test; anything else is not expected.
    blocks = re.findall(r"WARNING: ThreadSanitizer:.*?SUMMARY: ThreadSanitizer: [^\n]*", r.stderr, re.S)
    assert all("xz_recorder_ring_ready" in b and ("audio" in b or "record" in b) for b in blocks), r.stderr[-3000:]
    races = blocks
    assert "PASS recorder ring" in r.stdout, r.stdout + r.stderr[-3000:]
    print("tsan: only the intended meeting of the copy and the exchange" if races else "tsan: clean")
for name, job, message in (("untouched", untouched, "FAIL the audio thread still takes page faults"), ("forked", forked, "FAIL a later fork brings the page faults back")):
    r = job.result()
    assert r.returncode == 1 and message in r.stdout, name + " was not caught: " + r.stdout + r.stderr
    print(name + ": caught (" + message[5:] + ")")

build = (root / "build.py").read_text(encoding="utf8")
assert '"recorder_ring.c"' in build and '"stock_gap.c"' in build, "not linked into the runtime"
# A fork of the player is what write-protects the ring (xz_spawn.h): nothing linked into it may spawn without attributes.
for source in ("doom/native_bridge.c", "network/linux_os.c", "ota/native_update.c", "sdk/xz_sdk_host.c", "support/native_support.c"):
    text = (root / source).read_text(encoding="utf8")
    assert "xz_spawn_without_copy(&attributes)" in text and not re.search(r"posix_spawn\([^;]*&actions,\s*NULL", text), source + " forks the player"
print("PASS recorder ring")
