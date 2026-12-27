#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usb_stock.c against the stock player's own code (firmware 1.26, yours; nothing of it is in this repository).

Runs ui::UsbMountManager's constructor, regist and run (the thread that reads udev's notices) with its PathDecider in an
emulator. The notices, files, clock and system calls are fixtures; every list, choice and callback is stock's. Checked:
usb_stock.c reads the same choice, list and library flags stock holds; stock picks the first stick with a library, keeps it
while others come, takes nothing by itself after a pull; the one notice usb_stock.c asks for makes stock take the stick it
named; stock chooses nothing from more than four partitions, and an "umount" of another stick only leaves the list.

    python3 verify_usb_stock_player.py --rbp FILE      needs gcc, pyelftools and unicorn
"""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

RBP = "6571c40b0523954d4091a4649f8200c4c615492fc37bae7f86cc89c6289510d2"
ROOT = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument("--rbp", type=Path, default=os.environ.get("XZ_STOCK_RBP"))
p.add_argument("--out", type=Path)
a = p.parse_args()
if not a.rbp or not Path(a.rbp).exists():
    print("SKIPPED: needs --rbp, the stock player of firmware 1.26 (or $XZ_STOCK_RBP)")
    raise SystemExit(77)
try:
    from elftools.elf.elffile import ELFFile
    from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP
except ImportError as missing:
    print("SKIPPED: needs the Python package", missing.name)
    raise SystemExit(77)
assert hashlib.sha256(Path(a.rbp).read_bytes()).hexdigest() == RBP, "not the 1.26 player"

SINGLETON, EMPTY, HEAP, STACK, END = 0x1C8A380, 0x1C8BD48, 0x50000000, 0x60000000, 0x70000000
uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
with open(a.rbp, "rb") as f:
    loads = [s for s in ELFFile(f).iter_segments() if s["p_type"] == "PT_LOAD"]
    low, high = min(s["p_vaddr"] for s in loads) & ~0xFFF, (max(s["p_vaddr"] + s["p_memsz"] for s in loads) + 0xFFF) & ~0xFFF
    uc.mem_map(low, high - low)
    for s in loads:
        uc.mem_write(s["p_vaddr"], s.data())
uc.mem_map(HEAP, 0x400000)
uc.mem_map(STACK, 0x100000)
uc.mem_map(END, 0x1000)
top = HEAP


def word(at):
    return struct.unpack("<I", uc.mem_read(at, 4))[0]


def put(at, value):
    uc.mem_write(at, struct.pack("<I", value & 0xFFFFFFFF))


def new(size):
    global top
    at, top = top, top + ((size + 15) & ~15)
    return at


def cstring(at):
    out = bytearray()
    while (c := uc.mem_read(at + len(out), 1)[0]):
        out.append(c)
    return out.decode()


def text(value):
    """juce::String's shared text: a reference count and a length, then 32-bit characters."""
    at = new(12 + 4 * len(value))
    uc.mem_write(at, struct.pack("<II", 1 << 20, len(value)) + value.encode("utf-32-le") + bytes(4))
    return at + 8


def string(at):
    return wide(word(at))


def wide(at):
    out = ""
    while (c := word(at)):
        out, at = out + chr(c), at + 4
    return out


# ---- what stock calls, replaced by fixtures: address -> function(r0, r1, r2, r3) -> r0 ----
notices, libraries, said, callbacks, timers = [], set(), [], [], []


def store(at, value):
    put(at, text(value))
    return at


def next_notice(node, buffer, slot, _):
    if not notices:
        uc.mem_write(manager + 56, b"\1")  # the thread's own exit flag
        return 0
    kind, port, path = notices.pop(0)
    uc.mem_write(buffer, path.encode() + b"\0")
    put(slot, port)
    return kind


def add_node(node, before, *_):
    last = word(before + 4)
    put(node, before), put(node + 4, last), put(last, node), put(before + 4, node)
    return 0


def callback(this, kind, path, port):
    callbacks.append((this, kind, string(path), port))
    return 0


NOTIFY = END + 0x100
nothing = lambda *_: 0


def to_cstring(this, *_):
    value = string(this).encode() + b"\0"
    at = new(len(value))
    uc.mem_write(at, value)
    return at


STUBS = {
    0xE93C: lambda size, *_: new(size), 0xF32C: nothing, 0xE96C: add_node,                       # new, delete, list hook
    0xED44: lambda form, *_: said.append(cstring(form)) or 0,                                    # printf
    0xF9B0: lambda s, *_: len(cstring(s)), 0xFBA8: lambda x, y, *_: int(cstring(x) != cstring(y)),  # strlen, strcmp
    0xF320: lambda x, y, *_: (wide(x) > wide(y)) - (wide(x) < wide(y)),                          # wcscmp
    0xFD70: lambda *_: 0xFFFFFFFF, 0xF6BC: nothing,                                              # blkid: no cache
    0x34D7E8: nothing, 0x35AAD4: nothing, 0x35AB34: nothing, 0x3CD00: nothing,                   # Thread, its priority
    0x3548A0: nothing, 0x354BF0: nothing, 0x3548E8: lambda timer, ms, *_: timers.append((timer, ms)) or 0,
    0x357AA8: nothing, 0x357AF4: nothing, 0x357B0C: nothing,                                     # CriticalSection
    0x2DF9D4: lambda *_: 0x1234, 0x2DFC8C: next_notice, 0x2DFF48: nothing,                       # the notice node, mk_dir
    0x3486D0: lambda this, s, *_: store(this, cstring(s) if s else ""),
    0x349580: lambda out, s, tail, _: store(out, string(s) + cstring(tail)),
    0x349288: lambda out, head, s, _: store(out, cstring(head) + string(s)),
    0x34ABE8: lambda out, s, sub, whole: store(out, string(s)[string(s).index(string(sub)):] if string(sub) in string(s) else ""),
    0x34C790: to_cstring,
    0x34C120: lambda s, buffer, *_: uc.mem_write(buffer, string(s).encode() + b"\0") or 0,
    0x33D1B8: lambda this, s, *_: store(this, string(s)), 0x33CA24: lambda this, *_: int(string(this) in libraries),  # File
    0x297178: nothing, 0x297068: nothing,                                                        # settings files
    NOTIFY: callback,
}


def hook(_, at, size, __):
    if at in STUBS:
        regs = [uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        uc.reg_write(UC_ARM_REG_R0, (STUBS[at](*regs) or 0) & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))


uc.hook_add(UC_HOOK_CODE, hook)


def call(at, *args):
    for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
        uc.reg_write(reg, value)
    uc.reg_write(UC_ARM_REG_SP, STACK + 0xF0000)
    uc.reg_write(UC_ARM_REG_LR, END)
    uc.emu_start(at, END, count=5_000_000)
    assert uc.reg_read(UC_ARM_REG_PC) == END, "stock code did not return from " + hex(at)


# ---- usb_stock.c, reading the emulated player ----
class Entry(ctypes.Structure):
    _fields_ = [("path", ctypes.c_char * 64), ("library", ctypes.c_int)]


class Port(ctypes.Structure):
    _fields_ = [("known", ctypes.c_int), ("selected", ctypes.c_char * 64), ("listed", ctypes.c_int), ("list", Entry * 16), ("idle", ctypes.c_int)]


READ = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_size_t)
MOUNTED = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_char_p)


@READ
def read(_, at, out, size):
    try:
        ctypes.memmove(out, bytes(uc.mem_read(at, size)), size)
        return 0
    except Exception:
        return -1


with tempfile.TemporaryDirectory() as tmp:
    library = Path(tmp) / "usb_stock.so"
    subprocess.run(["gcc", "-shared", "-fPIC", "-O1", "-Wall", "-Wextra", "-Werror", str(ROOT / "usb_stock.c"), "-o", str(library)], check=True)
    ours = ctypes.CDLL(str(library))
WAIT, SEND, DONE, FULL = range(4)


def look(port=0):
    out = Port()
    assert ours.xz_usb_stock_port(read, None, port, ctypes.byref(out)) == 1, "usb_stock.c did not recognise stock's objects"
    # The same facts from stock's own object, by the offsets its code uses.
    decider = word(manager + (76 if port == 0 else 80))
    assert out.selected.decode() == string(decider + 24)
    assert out.listed == (word(decider + 32) - word(decider + 28)) // 12
    return out


def handover(mounted, port=0):
    path = ctypes.create_string_buffer(64)
    state = look(port)
    return ours.xz_usb_stock_handover(ctypes.byref(state), MOUNTED(lambda _, m: int(m.decode() in mounted)), None, path), path.value.decode()


def start():
    global manager, storage
    put(EMPTY, text(""))
    manager = new(0x80)
    call(0x2973B4, manager)  # UsbMountManager::UsbMountManager
    put(SINGLETON, manager)
    vtable = new(16)
    put(vtable + 8, NOTIFY)
    storage = []
    for port in (1, 2):
        s = new(0x500)
        put(s, 0x47AA90), put(s + 0x78, vtable), put(s + 0x84, port), put(s + 0x88, 0)
        call(0x297564, manager, s + 0x78)  # UsbMountManager::regist
        storage.append(s)
    callbacks.clear(), said.clear(), timers.clear(), libraries.clear()


def tell(*items):
    """items through stock's own thread; what it told the storage managers comes back, one entry per notice."""
    callbacks.clear(), said.clear()
    notices.extend(items)
    uc.mem_write(manager + 56, b"\0")
    call(0x297ED8, manager)  # UsbMountManager::run
    return [(kind, path) for this, kind, path, port in callbacks if this == storage[0] + 0x78 and kind in (0, 1, 2)]


MOUNT, UMOUNT = 1, 2  # what read_sf_rbp (0x2dfc8c) returns for "mount " and "umount "
A, B, C, D, E = ("/media/usb1/sd%s1" % c for c in "abcde")


def stick(path, has=True):
    if has:
        libraries.add(path + "/PIONEER/rekordbox/export.pdb")
    return MOUNT, 1, path


# The first library is taken at once, later ones are only listed.
start()
assert look().selected == b"" and look().listed == 0 and look().idle == 1
assert tell(stick(A)) == [(0, A)] and look().selected.decode() == A
put(storage[0] + 0x88, 2)
assert tell(stick(B), stick(C)) == [] and [e.path.decode() for e in look().list[:3]] == [A, B, C] and all(e.library for e in look().list[:3])
assert any("UNMOUNT was not executed before" in s for s in said)
assert not look().idle and handover({A, B, C})[0] == DONE and look(1).listed == 0
# Another stick goes: quiet, off the list.
assert tell((UMOUNT, 1, C)) == [] and look().listed == 2 and look().selected.decode() == A
tell(stick(C))
# Stock's own goes: it says so, clears its choice and takes nothing in its place.
assert tell((UMOUNT, 1, A)) == [(2, A)] and look().selected == b"" and look().listed == 2
put(storage[0] + 0x88, 3), put(storage[0] + 0x94, 0x01020201)
assert handover({B, C})[0] == WAIT
put(storage[0] + 0x88, 0), put(storage[0] + 0x94, 0)
# usb_stock.c's one notice: stock takes exactly the stick it named.
answer, path = handover({B, C})
assert answer == SEND and path == B and tell((MOUNT, 1, path)) == [(0, B)] and look().selected.decode() == B and look().listed == 3
put(storage[0] + 0x88, 2)
assert handover({B, C})[0] == DONE
# B went on the list twice; it leaves it whole, and C is next. Then nobody is left.
assert tell((UMOUNT, 1, B)) == [(2, B)] and look().listed == 1
put(storage[0] + 0x88, 0)
answer, path = handover({C})
assert answer == SEND and path == C and tell((MOUNT, 1, C)) == [(0, C)]
assert tell((UMOUNT, 1, C)) == [(2, C)] and look().listed == 0 and handover(set())[0] == DONE
print("PASS stock's own mount thread: usb_stock.c reads its choice and list; one notice hands the port to the stick named, none when none is left")

# A stick without a library waits five seconds; one with a library that comes meanwhile is taken at once, though listed later.
start()
assert tell(stick(A, False)) == [] and timers[-1][1] == 5000 and not look().list[0].library
assert tell(stick(B)) == [(0, B)] and handover({A, B})[0] == WAIT  # chosen, its manager not told to start yet
print("PASS a stick without a library is passed over for one with a library")

# More than four partitions: stock takes nothing, so nothing is asked of it until one goes.
start()
tell(*(stick(x) for x in (A, B, C, D, E)))
assert look().selected.decode() == A and look().listed == 5
tell((UMOUNT, 1, A))
assert look().listed == 4 and handover({B, C, D, E})[0] == FULL
assert tell((MOUNT, 1, B)) == [] and look().selected == b"" and any("No Path Candidate" in s for s in said)  # why: this is what it would do
start()
tell(*(stick(x) for x in (A, B, C, D, E)))
tell((UMOUNT, 1, A)), tell((UMOUNT, 1, C))
answer, path = handover({B, D, E})
assert answer == SEND and tell((MOUNT, 1, path)) == [(0, B)] and path == B and look().listed == 4
print("PASS stock's limit of four partitions: no notice above it, a hand-over again below it")
print("PASS verify_usb_stock_player")
