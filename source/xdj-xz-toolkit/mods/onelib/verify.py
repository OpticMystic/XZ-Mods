# SPDX-License-Identifier: MIT
"""Verify mods/onelib (the XZ's Device Library Plus reader) against builder/onelibrary.py, the desktop app's reader.

Builds onelib_dump with gcc in WSL (ASan + UBSan), then:
  1. crypto: SHA-512, HMAC-SHA512, PBKDF2 and AES-256-CBC against hashlib / cryptography on random inputs;
  2. every table of every database, every column, every row: equal to the oracle's (text compared as bytes);
  3. broken files: a truncated database and a wrong key fail in both readers, a damaged page fails the C reader's
     scan of that table, and a WAL with a torn last frame is read up to its last commit by both.

    python verify.py [--gen DIR] [--keep]      (from source/xdj-xz-toolkit/mods/onelib)
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import os
from pathlib import Path
import random
import shutil
import sqlite3
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
TOOLKIT = HERE.parent.parent
sys.path.insert(0, str(TOOLKIT))
from builder import onelibrary  # noqa: E402
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes  # noqa: E402

FIXTURES = TOOLKIT / "builder" / "tests" / "fixtures" / "onelibrary"


def wsl_path(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    return "/mnt/" + s[0].lower() + s[2:] if s[1] == ":" else s


def wsl(command: str, stdin: str | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(["wsl", "-d", "Ubuntu", "--exec", "bash", "-c", command], input=stdin, capture_output=True,
                          text=True, encoding="utf-8", errors="replace")


def build(out: str) -> str:
    src = wsl_path(HERE)
    r = wsl(f"mkdir -p {out} && cd {src} && gcc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined "
            f"-fno-sanitize-recover=all -pthread onelib.c onelib_crypto.c onelib_dump.c -o {out}/onelib_dump")
    assert r.returncode == 0, r.stdout + r.stderr
    return f"{out}/onelib_dump"


def check_crypto(tool: str) -> int:
    rng = random.Random(7)
    n = 0
    for size in (0, 1, 15, 16, 63, 64, 111, 112, 127, 128, 129, 255, 256, 1000, 4016, 8192):
        data = bytes(rng.randrange(256) for _ in range(size))
        r = wsl(f"{tool} --crypto '{data.hex()}'")
        assert r.returncode == 0, r.stderr
        got = dict(line.split(" ", 1) if " " in line else (line, "") for line in r.stdout.splitlines())
        assert got["sha512"] == hashlib.sha512(data).hexdigest(), size
        assert got["hmac"] == hmac.new(b"key", data, "sha512").hexdigest(), size
        assert got["pbkdf2"] == hashlib.pbkdf2_hmac("sha512", data, b"salt", 1000, 32).hex(), size
        m = len(data) // 16 * 16
        d = Cipher(algorithms.AES(bytes(range(32))), modes.CBC(bytes(range(16)))).decryptor()
        assert got.get("aes", "") == (d.update(data[:m]) + d.finalize()).hex(), size
        n += 1
    return n


def oracle(db: Path):
    """Every table's columns and rows from builder.onelibrary (bytes for text)."""
    wal = db.with_name(db.name + "-wal")
    image = onelibrary.decrypt(db.read_bytes(), wal.read_bytes() if wal.is_file() else b"")
    c = sqlite3.connect(":memory:")
    c.deserialize(image)
    c.text_factory = bytes
    tables = {}
    for (name,) in c.execute("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name"):
        name = name.decode()
        cols = [r[1].decode() for r in c.execute(f'PRAGMA table_info("{name}")')]
        rows = c.execute(f'SELECT rowid, {", ".join(chr(34) + x + chr(34) for x in cols)} FROM "{name}" ORDER BY rowid').fetchall()
        tables[name] = (cols, rows)
    c.close()
    return tables


def encode(v) -> str:
    if v is None:
        return "N"
    if isinstance(v, int):
        return f"I{v}"
    if isinstance(v, float):
        return "F" + repr(v)
    if isinstance(v, bytes):
        return "S" + v.hex()
    raise TypeError(type(v))


def check_db(tool: str, db: Path) -> int:
    tables = oracle(db)
    spec = "".join(f"{t} {' '.join(cols)}\n" for t, (cols, _) in tables.items())
    r = wsl(f"{tool} {wsl_path(db)}", spec)
    assert r.returncode == 0, (db, r.stdout[-500:], r.stderr[-2000:])
    lines = r.stdout.splitlines()
    rows = 0
    at = 0
    for t, (cols, expected) in tables.items():
        assert lines[at] == f"T {t}", (db, lines[at], t)
        at += 1
        got = []
        while not lines[at].startswith("E "):
            got.append(lines[at])
            at += 1
        assert lines[at] == "E 0", (db, t, lines[at])
        at += 1
        want = []
        for row in expected:
            fields = [str(row[0])]
            for v in row[1:]:
                if isinstance(v, float):
                    fields.append("F" + format(v, ".17g"))
                else:
                    fields.append(encode(v))
            want.append("|".join(fields))
        assert got == want, (db, t, next((g, w) for g, w in zip(got + [None] * len(want), want) if g != w))
        rows += len(got)
    return rows


def open_code(tool: str, db: Path) -> str:
    r = wsl(f"{tool} --stats {wsl_path(db)}")
    return r.stdout.strip()


def python_fails(db: Path) -> bool:
    try:
        oracle(db)
    except onelibrary.OneLibraryError:
        return True
    return False


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--gen", type=Path, default=HERE / ".build" / "pairs")
    p.add_argument("--keep", action="store_true")
    a = p.parse_args()
    tool = build("~/xz-onelib-verify")
    print(f"crypto: {check_crypto(tool)} input sizes equal to hashlib/cryptography")
    gen = a.gen
    if gen.exists():
        shutil.rmtree(gen)
    make = [sys.executable, str(HERE / "make_pair.py")]
    cases = {
        "same": ["--pdb", "1-300", "--plus", "1-300"],
        "plus-more": ["--pdb", "1-300", "--plus", "1-800"],
        "pdb-more": ["--pdb", "1-800", "--plus", "1-300"],
        "disjoint": ["--pdb", "1-300", "--plus", "301-600"],
        "plus-only": ["--pdb", "none", "--plus", "1-400"],
        "wal-only": ["--pdb", "1-100", "--plus", "1-500", "--wal", "1.0"],
        "no-wal": ["--pdb", "1-100", "--plus", "1-500", "--wal", "0"],
        "wrong-key": ["--pdb", "1-50", "--plus", "1-50", "--passphrase", "not the rekordbox key"],
    }
    for name, args in cases.items():
        subprocess.run(make + [str(gen / name)] + args, check=True, capture_output=True)
    dbs = [FIXTURES / "rekordbox7-sample" / "exportLibrary.db", FIXTURES / "wal-profile" / "exportLibrary.db"]
    dbs += [gen / n / "PIONEER" / "rekordbox" / "exportLibrary.db" for n in cases if n != "wrong-key"]
    for db in dbs:
        rows = check_db(tool, db)
        print(f"PASS parity {db.parent.parent.parent.name if 'gen' in db.parts or '.build' in db.parts else db.parent.name}: "
              f"{rows} rows equal; {open_code(tool, db)}")
    # Broken files.
    wrong = gen / "wrong-key" / "PIONEER" / "rekordbox" / "exportLibrary.db"
    assert python_fails(wrong) and open_code(tool, wrong).startswith("OPEN -2 locked"), open_code(tool, wrong)
    print("PASS wrong key: both refuse (C: locked)")
    src = gen / "plus-more" / "PIONEER" / "rekordbox"
    broken = gen / "broken"
    broken.mkdir()
    trunc = broken / "truncated.db"
    data = (src / "exportLibrary.db").read_bytes()
    trunc.write_bytes(data[: len(data) - 1000])
    assert python_fails(trunc) and open_code(tool, trunc).startswith("OPEN -3 damaged"), open_code(tool, trunc)
    print("PASS truncated database: both refuse (C: damaged)")
    # A flipped byte in the last page of the main file: the C reader fails the scan that reads that page.
    damaged = broken / "damaged.db"
    blob = bytearray((gen / "no-wal" / "PIONEER" / "rekordbox" / "exportLibrary.db").read_bytes())
    blob[-3000] ^= 0x55
    damaged.write_bytes(bytes(blob))
    assert python_fails(damaged)
    r = wsl(f"{tool} {wsl_path(damaged)}", "".join(f"{t} rowid\n" for t in oracle(gen / "no-wal" / "PIONEER" / "rekordbox" / "exportLibrary.db")))
    assert ("E -3" in r.stdout or "OPEN -3" in r.stdout), r.stdout[-400:]
    print("PASS damaged page: both refuse (C: the scan reading it ends damaged, open of an intact schema works)")
    # A torn last WAL frame: both readers stop at the last commit.
    torn_dir = broken / "torn"
    torn_dir.mkdir()
    shutil.copyfile(src / "exportLibrary.db", torn_dir / "exportLibrary.db")
    wal = (src / "exportLibrary.db-wal").read_bytes()
    (torn_dir / "exportLibrary.db-wal").write_bytes(wal[: len(wal) - 2000])
    rows = check_db(tool, torn_dir / "exportLibrary.db")
    print(f"PASS torn WAL: {rows} rows equal to the oracle")
    if not a.keep:
        shutil.rmtree(gen, ignore_errors=True)
    print("onelib verify: PASS")


if __name__ == "__main__":
    main()
