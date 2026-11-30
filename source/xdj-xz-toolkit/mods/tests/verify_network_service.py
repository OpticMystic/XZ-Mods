"""Network worker: the real service and the real Linux transaction logic against a recorded OS boundary, host
sanitizers. Apply, rollback, DHCP lease, renewal and expiry, and the periodic check that runs late on a busy unit
(it must not give the lease up: on the unit that restarted the DHCP client about once a minute under load)."""
import argparse, subprocess
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument("--out", required=True, type=Path)
a = p.parse_args()
a.out.mkdir(parents=True, exist_ok=True)
root = Path(__file__).resolve().parents[1]
def linux(path):
    s = str(path.resolve()).replace("\\", "/")
    return "/mnt/" + s[0].lower() + s[2:]
def run(*args):
    subprocess.run(["wsl", "-d", "Ubuntu", "--cd", linux(root), "--exec", *map(str, args)], check=True)
binary = a.out / "test-network-service"
# -std=c11, not gnu11: the test names a variable "linux". The wraps hold the worker to the monotonic clock.
run("gcc", "-std=c11", "-O1", "-g", "-UNDEBUG", "-pthread", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
    "-I.", "-Wl,--wrap=clock_gettime,--wrap=syscall", "network/tests/test_service.c", "network/service.c",
    "network/linux.c", "network/lease.c", "network/validate.c", "network/follow.c", "-o", linux(binary))
run(linux(binary))
# Stock-following MODS DHCP (follow.h): the pure decisions against a simulated eth0.
follow = a.out / "test-network-follow"
run("gcc", "-std=c11", "-O1", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-I.",
    "network/tests/test_follow.c", "network/follow.c", "-o", linux(follow))
run(linux(follow))
print("PASS network service host fixtures; a late periodic check keeps the lease, an expired lease is given up")
# Stock Link file service (network/fns_guard.c): a model of its shared reply cache run by two service threads.
# Without the guard AddressSanitizer must find the request freed under its handler; with it the run must be clean.
fns = a.out / "test-fns-guard"
run("gcc", "-std=gnu11", "-O1", "-g", "-pthread", "-fsanitize=address", "-DXZ_FNS_GUARD_TEST", "-I.",
    "network/tests/test_fns_guard.c", "network/fns_guard.c", "-o", linux(fns))
stock = subprocess.run(["wsl", "-d", "Ubuntu", "--cd", linux(root), "--exec", linux(fns), "stock"], capture_output=True, text=True)
assert stock.returncode != 0 and "heap-use-after-free" in stock.stderr, "the stock model did not show the use-after-free"
run(linux(fns), "guarded")
# The 8 bytes the hook replaces must be the stock prologue (XZ_STOCK_RBP = the 1.26 rbp, as for the other suites).
import os
rbp = os.environ.get("XZ_STOCK_RBP")
if rbp and Path(rbp).is_file():
    data = Path(rbp).read_bytes()
    # .text is mapped at file offset = address - 0x8000 in this binary (first PT_LOAD at 0x8000, offset 0)
    assert data[0x3286c0 - 0x8000:0x3286c0 - 0x8000 + 8] == bytes.fromhex("f0412de908d04de2"), "FNS_tkfRpcIncomingData prologue differs"
    for address, prologue, name in ((0x334398, "f0452de90cd04de2", "FNS_tkfMountProcedureUmnt"),
                                    (0x3344ec, "f8402de90060a0e1", "FNS_tkfMountProcedureUmntAll"),
                                    (0x32891c, "f0402de9007051e2", "FNS_tkfRpcReplySuccess")):
        assert data[address - 0x8000:address - 0x8000 + 8] == bytes.fromhex(prologue), name + " prologue differs"
    print("PASS fns_guard prologues match the stock rbp")
print("PASS fns_guard: stock model use-after-free reproduced, guarded model clean")
# Keep mounts (network/fns_guard.c): another job's UMNT from the same address must not make a reader's handle stale.
keep = a.out / "test-fns-keep-mounts"
run("gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-DXZ_FNS_GUARD_TEST",
    "-I.", "network/tests/test_fns_keep_mounts.c", "network/fns_guard.c", "-pthread", "-o", linux(keep))
run(linux(keep))
print("PASS fns_guard keep mounts: stock model goes stale on another job's UMNT, hooked model keeps the handle")
