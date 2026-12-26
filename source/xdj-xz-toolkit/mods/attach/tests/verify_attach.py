"""Attaching to a running player (docs/live-attach.md).

Always: host tests of the pure parts, the plan against every hook call in the sources, and the source rules.
With --qemu, --kernel, --sysroot and --zig: a four-core ARM machine in qemu-system-arm, with a glibc 2.13 and a stand-in for
the player that has every hooked function at its real address (fake_player.c), attached to by the real xz-attach, attach_runtime.c
and hot_hook.c while six threads call the hooked functions.

  --kernel   any 32-bit ARM kernel for "-M virt", e.g. Debian's installer-armhf netboot/vmlinuz
  --sysroot  a directory with lib/ld-linux.so.3 and the glibc 2.13 libraries, e.g. Debian 7's libc6_2.13-38+deb7u10_armel.deb, unpacked

What this cannot show: cache maintenance (qemu keeps code and data coherent by itself) and the real player's timing.
"""
from __future__ import annotations
import argparse, hashlib, os, pathlib, re, shutil, stat, struct, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parent
MODS = HERE.parents[1]
SLOTS = {0x479090: 0x28e88c, 0x478d3c: 0x27f074, 0x3ea45c: 0x18194c}
OWN = {0x13ad0c: "440050e30100a083", 0xd9fb8: "800080e0ac3c07e3"}  # attach_runtime.c register_extras
UNUSED = {0x25d7f4, 0x2bde78, 0x11648c}  # accepted by xz_hook_arm, armed by no module (the last by a test-only trace)
IMPORTS = (0x4b5b34, 0x4b5b78, 0x4b5810, 0x4b5690)


def text(path):
    return path.read_text(encoding="utf-8").replace("\r\n", "\n")


def plan_rows():
    return [(int(a, 16), g) for a, g in re.findall(r"^\s*\{(0x[0-9a-f]+), XZ_ATTACH_([A-Z]+), ", text(MODS / "attach_plan.c"), re.M)]


def guards():
    """Address -> the 8 bytes xz_hook_arm accepts there, from its own source and ram/abi.h."""
    source = text(MODS / "runtime.c")
    hook = source[source.index("int xz_hook_arm("):source.index("int xz_runtime_beat_jump(")]
    bytes_of = lambda s: bytes(int(b, 16) for b in s.split(","))
    named = {n: bytes_of(b) for n, b in re.findall(r"(\w+)\s*\[8\]\s*=\s*\{([^}]*)\}", hook)}
    found = {int(a, 16): named[n] for a, n in re.findall(r"address\s*==\s*(0x[0-9a-f]+)\s*\?\s*(\w+)", hook)}
    found.update({int(a, 16): named[n] for a, n in re.findall(r"if\(address==(0x[0-9a-f]+)\)guard=(\w+);", hook)})
    for block in (hook, text(MODS / "ram/abi.h")):
        found.update({int(a, 16): bytes_of(b) for a, b in re.findall(r"\{(0x[0-9a-f]+),\{([^}]*)\}\}", block)})
    return found


def hook_calls():
    """Every address the runtime's modules pass to xz_hook_arm or xz_hook_slot, test-only traces left out."""
    calls = {}
    for path in sorted(MODS.rglob("*.c")):
        relative = path.relative_to(MODS)
        if path.name.startswith("test_") or "tests" in relative.parts or path.name in ("plustrace.c", "dbtap.c"):
            continue
        body = text(path)
        for argument in re.findall(r"xz_hook_(?:arm|slot)\(\s*([A-Za-z0-9_\.\[\]>-]+)\s*,", body):
            if argument.startswith("0x"):
                calls.setdefault(int(argument.rstrip("uU"), 16), str(relative))
            elif argument != "uint32_t":
                calls.setdefault(argument, str(relative))
    return calls


def host(zig_or_cc, work):
    test = work / "test-hot-hook"
    rows, known = plan_rows(), guards()
    words = [struct.unpack("<I", known[a][:4])[0] for a, _ in rows if a in known] + [struct.unpack("<I", bytes.fromhex(g)[:4])[0] for g in OWN.values()]
    (work / "plan_words.h").write_text("static const unsigned plan_words[] = {" + ",".join(hex(w) + "u" for w in words) + "};\n")
    subprocess.run([*zig_or_cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-DXZ_ATTACH_NO_RUNTIME", "-I" + str(work), "-I" + str(MODS),
                    str(HERE / "test_hot_hook.c"), str(MODS / "hot_hook.c"), str(MODS / "attach_plan.c"), str(MODS / "attach_runtime.c"),
                    "-o", str(test)], check=True)
    subprocess.run([str(test)], check=True)
    # Once as it is, once under the thread sanitizer where this compiler has it.
    for name, more in (("test-emutls", []), ("test-emutls-tsan", ["-fsanitize=thread", "-g"])):
        built = subprocess.run([*zig_or_cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-D_GNU_SOURCE", *more, str(HERE / "test_emutls.c"),
                                "-pthread", "-o", str(work / name)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if built.returncode and more:
            print("SKIP emulated thread-locals under the thread sanitizer: this compiler cannot build it")
            continue
        assert not built.returncode, built.stdout
        subprocess.run([str(work / name)], check=True)
    addresses = [a for a, _ in rows]
    assert len(set(addresses)) == len(addresses), "an address is in the plan twice"
    calls = hook_calls()
    missing = [hex(a) for a in calls if isinstance(a, int) and a not in addresses]
    assert not missing, f"hooks without a row in attach_plan.c: {missing}"
    rowless = set(known) - set(addresses) - UNUSED
    assert not rowless, f"xz_hook_arm accepts addresses without a row: {[hex(a) for a in rowless]}"
    unexplained = set(addresses) - set(known) - set(SLOTS) - set(OWN) - set(IMPORTS)
    assert not unexplained, f"rows without a guard: {[hex(a) for a in unexplained]}"
    groups = [g for _, g in rows]
    order = list(dict.fromkeys(groups))
    assert all(groups[i] == groups[i - 1] or groups[i] not in groups[:i] for i in range(1, len(groups))), "a group is split"
    declared = re.findall(r"XZ_ATTACH_([A-Z]+),", text(MODS / "attach_plan.h"))
    assert order == declared, "rows and groups are in different orders"
    place = {a: i for i, a in enumerate(addresses)}
    # The player can run with the first N words of a group (attach_plan.c says why each pair matters).
    for first, then in [(a, 0x373a7c) for a in (0x374390, 0x374428, 0x36d064, 0x37413c, 0x10b35c, 0x12a130)] + [
            (0x172264, 0x171fd0), (0x21addc, 0x171fd0), (0x2028a0, 0x171fd0), (0x171fd0, 0x20594c), (0x3286c0, 0x334398), (0x3286c0, 0x3344ec),
            (0x13951c, 0xa9374), (0x1656c4, 0x156958), (0x348dc, 0x34ba0), (0x34ba0, 0x8fd5c), (0x34ba0, 0x76284)]:
        assert place[first] < place[then], f"{first:#x} must be armed before {then:#x}"
    assert addresses[max(i for i, g in enumerate(groups) if g == "SCREEN")] == 0x3ea45c
    named = sorted(str(a) for a in calls if not isinstance(a, int))
    print(f"PASS plan: {len(rows)} words in {len(order)} groups, every hook call has a row (indirect ones: {', '.join(named) or 'none'})")
    return rows, known


def undo(guard):
    """Assembly that takes back what the two first instructions did to the stack and to r4-r11."""
    lines = []
    for word in struct.unpack("<2I", guard):
        if word & 0xffff0000 == 0xe92d0000:
            names = [("r%d" % r) if r < 13 else "lr" for r in range(16) if word >> r & 1]
            lines.insert(0, "pop {%s}" % ",".join(names))
        elif word & 0xfffff000 == 0xe24dd000:
            lines.insert(0, "add sp,sp,#%d" % (word & 0xff))
            assert not word & 0xf00
        elif word == 0xe52d4004:
            lines.insert(0, "ldr r4,[sp],#4")
        elif word == 0xed2d8b04:
            lines.insert(0, "vpop {d8,d9}")
    return "\n    ".join(lines)


def generate(work, rows, known):
    code, bodies, table, group = [], [], [], []
    entries = []
    for i, (address, name) in enumerate(rows):
        guard = known.get(address) or (bytes.fromhex(OWN[address]) if address in OWN else None)
        target = address
        if address in SLOTS:
            target = SLOTS[address]
            guard, stock = bytes.fromhex("10402de90040a0e1"), struct.pack("<I", target)
        elif address in IMPORTS:
            target, stock = None, struct.pack("<I", 0xe8d4)
        else:
            stock = guard
        if target:
            entries.append((target, guard, i))
            bodies.append(f"body_{i}:\n    {undo(guard)}\n    movw r1,#:lower16:(fake_calls+{4*i})\n    movt r1,#:upper16:(fake_calls+{4*i})\n"
                          f"1:  ldrex r2,[r1]\n    add r2,r2,#1\n    strex r3,r2,[r1]\n    cmp r3,#0\n    bne 1b\n    movw r0,#{0x5700+i}\n    bx lr\n")
        table.append("{%#x,{%s}}" % (address, ",".join(hex(b) for b in stock.ljust(8, b"\0"))))
        group.append(name)
    words = [(a, struct.unpack("<2I", g), i) for a, g, i in entries]
    position = 0xe8d4
    code.append("movw r0,#0\n    bx lr")
    position += 8
    for address, (first, second), i in sorted(words):
        code.append(f".space {address - position}\n    .word {first:#x},{second:#x}\n    ldr pc,[pc,#-4]\n    .word body_{i}")
        position = address + 16
    for address in sorted(SLOTS):
        assert address >= position or address == 0x3ea45c
    slots = sorted(SLOTS)
    for address in slots:
        code.append(f".space {address - position}\n    .word {SLOTS[address]:#x}")
        position = address + 4
    imports, at = [], 0x4b5690
    for address in sorted(IMPORTS):
        imports.append(f".space {address - at}\n    .word 0xe8d4")
        at = address + 4
    (work / "player_code.S").write_text(
        "    .syntax unified\n    .arch armv7-a\n    .fpu vfpv3\n    .arm\n    .section .fixed,\"ax\",%progbits\n    " + "\n    ".join(code) +
        "\n    .text\n    .align 2\n" + "\n".join(bodies) + "    .section .imports,\"aw\",%progbits\n    " + "\n    ".join(imports) +
        "\n    .bss\n    .align 2\n    .global fake_calls\nfake_calls: .space 1024\n    .section .note.GNU-stack,\"\",%progbits\n")
    (work / "fake_hooks.h").write_text(
        "#include \"fake_player.h\"\n#define FAKE_COUNT %du\n#define FAKE_AUDIO %d\n" % (len(rows), list(dict.fromkeys(group)).index("AUDIO")) +
        "static const struct fake_hook fake_hooks[] __attribute__((unused)) = {%s};\n" % ",".join(table) +
        "static const unsigned char fake_group[] __attribute__((unused)) = {%s};\n" % ",".join(str(list(dict.fromkeys(group)).index(g)) for g in group) +
        "#define FAKE_EACH(F) " + " ".join(f"F({i})" for i in range(len(rows))) + "\n")
    # rbp's own shape: code to 0x4ad000, eight free pages, data from 0x4b5000 to 0x3eed000.
    (work / "player.ld").write_text("""PHDRS { head PT_PHDR PHDRS; interp PT_INTERP; code PT_LOAD FILEHDR PHDRS FLAGS(5); data PT_LOAD FLAGS(6); dynamic PT_DYNAMIC; tls PT_TLS; stack PT_GNU_STACK FLAGS(7); }
SECTIONS {
  . = 0x8000 + SIZEOF_HEADERS;
  .interp : { *(.interp) } :code :interp
  .hash : { *(.hash) } :code
  .gnu.hash : { *(.gnu.hash) }
  .dynsym : { *(.dynsym) }
  .dynstr : { *(.dynstr) }
  .gnu.version : { *(.gnu.version) }
  .gnu.version_r : { *(.gnu.version_r) }
  .rel.dyn : { *(.rel.dyn) }
  .rel.plt : { *(.rel.plt) }
  .fixed 0xe8d4 : { KEEP(*(.fixed)) }
  . = 0x47a000;
  .init : { KEEP(*(.init)) }
  .plt : { *(.plt) }
  .text : { *(.text .text.*) }
  .fini : { KEEP(*(.fini)) }
  .rodata : { *(.rodata .rodata.*) }
  .ARM.extab : { *(.ARM.extab*) }
  .ARM.exidx : { *(.ARM.exidx*) }
  .imports 0x4b5690 : { KEEP(*(.imports)) } :data
  . = 0x4b6000;
  .tdata : { *(.tdata .tdata.*) } :data :tls
  .tbss : { *(.tbss .tbss.*) } :data :tls
  .init_array : { *(.preinit_array) *(.init_array .init_array.*) *(.ctors) } :data
  .fini_array : { *(.fini_array .fini_array.*) *(.dtors) }
  .dynamic : { *(.dynamic) } :data :dynamic
  .got : { *(.got) *(.got.plt) } :data
  .data : { *(.data .data.*) }
  .bss : { *(.bss .bss.*) *(COMMON) . = 0x3eed000; }
  /DISCARD/ : { *(.comment) *(.debug*) *(.ARM.attributes) *(.note.*) }
}
""")


def run(command, **more):
    subprocess.run([str(c) for c in command], check=True, **more)


def cpio(files, target):
    """newc archive; files: name -> (mode, bytes)."""
    out = bytearray()
    for number, (name, (mode, data)) in enumerate([*files.items(), ("TRAILER!!!", (0, b""))], 1):
        path = name.encode() + b"\0"
        major, minor = (5, 1) if name == "dev/console" else (0, 0)
        out += b"070701" + b"".join(b"%08X" % v for v in (number, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(path), 0)) + path
        out += b"\0" * (-len(out) % 4) + data
        out += b"\0" * (-len(out) % 4)
    target.write_bytes(out)


def machine(args, work, rows, known):
    generate(work, rows, known)
    zig = [args.zig, "cc"]
    glibc = [*zig, "-target", "arm-linux-gnueabi.2.13", "-mcpu=cortex_a9", "-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-I" + str(work), "-I" + str(HERE), "-I" + str(MODS)]
    musl = [*zig, "-target", "arm-linux-musleabi", "-mcpu=cortex_a9", "-marm", "-static", "-O2", "-s", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I" + str(MODS)]
    player = work / "player"
    run([*glibc, "-no-pie", "-fno-pie", "-pthread", "-Wl,-z,max-page-size=0x8000", "-Wl,-T," + str(work / "player.ld"), HERE / "fake_player.c", work / "player_code.S",
         "-ldl", "-o", player])
    shared = [*glibc, "-fPIC", "-shared", "-fvisibility=hidden", "-pthread", "-Wl,-z,nodelete", "-Wl,-T," + str(MODS / "xz-relocations.ld"), "-ldl"]
    # Emulated processors stop for milliseconds when the host is busy: once with room for that, once with the real limits.
    for name, limits in (("libxz-mods.so", ["-DXZ_HOT_MEET_US=40000u", "-DXZ_HOT_AUDIO_MEET_US=40000u", "-DXZ_HOT_HOLD_US=200000u", "-DXZ_HOT_AUDIO_US=200000u", "-DXZ_HOT_ASK_US=40000u",
                                             "-DXZ_HOT_WRITE_US=200000u"]), ("libxz-mods-real.so", [])):
        run([*shared, "-femulated-tls", "-Dgetenv=xz_mods_getenv", "-DXZ_ATTACH_WATCH_S=4u", *limits, HERE / "fake_runtime.c",
             *(MODS / n for n in ("attach_runtime.c", "attach_plan.c", "hot_hook.c", "xz_emutls.c", "xz_thread.c")), "-o", work / name])
    run([*shared, HERE / "fake_receiver.c", "-o", work / "libxz-receiver.so"])
    digest = hashlib.md5(player.read_bytes()).hexdigest()
    own = ["-DANSWER_LIMIT_S=20", '-DXZ_ATTACH_PLAYERS="%s"' % digest, '-DXZ_ATTACH_EXE="/player"']
    sources = [MODS / "attach/xz_attach.c", MODS / "attach/bootstrap.S", MODS / "xz_md5.c"]
    run([*musl, *own, *sources, "-o", work / "xz-attach"])
    run([*musl, *own, "-DXZ_ATTACH_FAULTS", *sources, "-o", work / "xz-attach-faults"])
    run([*musl, "-DFAKE_TOTAL=%du" % len(rows), HERE / "guest_init.c", "-o", work / "init"])
    files = {d: (stat.S_IFDIR | 0o755, b"") for d in ("dev", "lib", "proc", "tmp", "sys")}
    files["dev/console"] = (stat.S_IFCHR | 0o600, b"")
    for name in ("init", "player", "xz-attach", "xz-attach-faults"):
        files[name] = (stat.S_IFREG | 0o755, (work / name).read_bytes())
    for name in ("libxz-mods.so", "libxz-mods-real.so", "libxz-receiver.so"):
        files["lib/" + name] = (stat.S_IFREG | 0o755, (work / name).read_bytes())
    for name in ("ld-linux.so.3", "libc.so.6", "libpthread.so.0", "libdl.so.2", "libm.so.6", "librt.so.1"):
        found = next((p for p in (args.sysroot / "lib" / name, args.sysroot / "lib/arm-linux-gnueabi" / name) if p.exists()), None)
        if not found:
            raise SystemExit(f"--sysroot has no lib/{name}")
        files["lib/" + name] = (stat.S_IFREG | 0o755, found.resolve().read_bytes())
    cpio(files, work / "initramfs.cpio")
    command = [args.qemu, "-M", "virt", "-cpu", "cortex-a15", "-smp", "4", "-m", "1024", "-accel", "tcg,thread=multi", "-nographic", "-nic", "none", "-no-reboot",
               "-kernel", args.kernel, "-initrd", work / "initramfs.cpio", "-append", f"console=ttyAMA0 quiet panic=-1 rounds={args.rounds}"]
    log = work / "machine.log"
    with log.open("wb") as stream:
        try:
            subprocess.run([str(c) for c in command], stdout=stream, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, timeout=args.timeout)
        except subprocess.TimeoutExpired:
            stream.write(b"\nTIMEOUT\n")
    output = log.read_text(errors="replace")
    print("\n".join(l for l in output.replace("\r", "").splitlines() if re.match(r"PASS|FAIL|INFO|==|XZ-ATTACH|TIMEOUT|Kernel panic", l)))
    stops = [int(n) for n in re.findall(r"borrowed, stopped for at most (\d+) us", output)]
    held = [(int(a), int(b)) for a, b in re.findall(r"armed words=\d+ held_us=(\d+) audio_core_us=(\d+)", output)]
    waits = sum(int(n) for n in re.findall(r" map_waits=(\d+)", output))
    if stops and held:
        print(f"MEASURED in the machine: borrowed thread stopped {min(stops)}-{max(stops)} us ({len(stops)} attaches); {len(held)} groups armed, "
              f"core 0 held {min(held)[0]}-{max(held)[0]} us, the audio core {min(a for _, a in held)}-{max(a for _, a in held)} us; {waits} meetings given up for the memory map")
    end = re.search(r"XZ-ATTACH-END (\d+)", output)
    if not end or end.group(1) != "0":
        raise SystemExit("FAILED: see " + str(log))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cc", default=shutil.which("cc") or "cc", help="host C compiler")
    parser.add_argument("--zig", default=shutil.which("zig"))
    parser.add_argument("--qemu", default=shutil.which("qemu-system-arm"))
    parser.add_argument("--kernel", type=pathlib.Path)
    parser.add_argument("--sysroot", type=pathlib.Path)
    parser.add_argument("--rounds", type=int, default=10, help="attaches at full level")
    parser.add_argument("--timeout", type=int, default=1200)
    parser.add_argument("--work", type=pathlib.Path)
    args = parser.parse_args()
    work = (args.work or pathlib.Path(tempfile.mkdtemp(prefix="xz-attach-"))).resolve()
    work.mkdir(parents=True, exist_ok=True)
    rows, known = host([args.cc], work)
    if args.kernel and args.sysroot and args.qemu and args.zig:
        machine(args, work, rows, known)
    else:
        print("SKIP the running machine: it needs --qemu, --kernel, --sysroot and --zig")


if __name__ == "__main__":
    main()
