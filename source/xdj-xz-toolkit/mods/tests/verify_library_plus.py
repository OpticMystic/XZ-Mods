# SPDX-License-Identifier: MIT
"""MODERN's library with both rekordbox libraries on a stick (Device Library = export.pdb, Device Library Plus =
exportLibrary.db): generated sticks (onelib/make_pair.py) through shell_library.c's merge, every list checked against
the generator's own tracks. Host gcc in WSL with ASan + UBSan; no device.

Cases: Device Library only (lists equal to the export alone), both with the same tracks, Plus has 500 more, the
Device Library has 500 more, disjoint, Plus only, all Plus tracks in the WAL, and broken Plus files (wrong key,
truncated, missing) that must leave the export's listing exactly as it is.

    python mods/tests/verify_library_plus.py --out DIR"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "onelib"))
sys.path.insert(0, str(root / "shell"))
sys.path.insert(0, str(root / "pdb"))
import make_pair  # noqa: E402
import make_large_export as big  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402


def linux(path) -> str:
    s = Path(path).resolve().as_posix()
    return "/mnt/" + s[0].lower() + s[2:] if os.name == "nt" else s


PREFIX = ["wsl", "-d", "Ubuntu", "--exec"] if os.name == "nt" else []


def run_case(binary: Path, stick: Path, extra=()) -> list[str]:
    # A Linux folder: page reads through /mnt/c are slow.
    script = ('t=$(mktemp -d "${HOME:-/tmp}/xz-plus-XXXXXX") && cp -r "$1"/. "$t"/ && "$2" "$t" "${@:3}"; rc=$?; rm -rf "$t"; exit $rc')
    r = subprocess.run(PREFIX + ["bash", "-c", script, "run", linux(stick), linux(binary), *extra], capture_output=True,
                       text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0, (stick, r.stdout[-2000:], r.stderr[-4000:])
    return r.stdout.splitlines()


def expected(pdb_ids, plus_ids, seed=1, universe=None):
    universe = universe or max(list(pdb_ids) + list(plus_ids) + [1])
    s = big.shape(universe)
    every = {i: make_pair.track(i, s, seed) for i in set(pdb_ids) | set(plus_ids)}
    lists = make_pair.playlists(s, universe, seed)
    return every, lists, s


def check(lines, pdb_ids, plus_ids, label):
    every, lists, s = expected(pdb_ids, plus_ids)
    pdb_set, plus_set = set(pdb_ids), set(plus_ids)
    union = sorted(pdb_set | plus_set)
    get = lambda prefix: [l[len(prefix) + 1:] for l in lines if l.startswith(prefix + " ")]
    count = get("COUNT")[0].split()
    assert int(count[0]) == len(union), (label, count, len(union))
    assert int(count[2]) == len(plus_set - pdb_set), (label, count)
    tracks = [l.split("|") for l in get("TRACK")]
    titles = [t[1] for t in tracks]
    assert sorted(titles) == sorted(every[i]["title"] for i in union), label
    for t in tracks:
        rid = int(t[0])
        number = int(t[1].rsplit(" ", 1)[1])
        src = every[number]
        if number in pdb_set:
            assert rid == number, (label, rid, number)  # the export row, by its own id
        else:
            assert rid == 0x40000000 + number + make_pair.PLUS_ID_OFFSET, (label, rid)
        assert t[2] == src["path"] and int(t[5]) == src["bpm"] and int(t[6]) == src["rating"], (label, t)
        assert int(t[7]) == src["color"] and t[8] == src["date"], (label, t)
        assert t[9] == src["comment"], (label, t)
        names = make_pair.names(s, 1)
        assert t[3] == (names["artist"][src["artist"] - 1] if src["artist"] else ""), (label, t)
        assert t[4] == names["key"][src["key"] - 1], (label, t)
    tl = [l for l in lines if l.startswith("TRACKLIST")][0].split("|")[1:]
    assert len(tl) == len(union) and len(set(tl)) == len(tl), label
    # ARTIST: one folder per name (the two libraries' artists of one name are one group)
    artists = [a.rsplit("|", 1) for a in get("ARTIST")]
    names = [a[0] for a in artists]
    assert len(names) == len(set(names)), (label, "an artist listed twice")
    want = {}
    nm = make_pair.names(s, 1)
    for i in union:
        a = every[i]["artist"]
        key = nm["artist"][a - 1] if a else "(UNKNOWN)"
        want[key] = want.get(key, 0) + 1
    assert {a: int(n) for a, n in artists} == want, label
    # PLAYLIST: the export's entries in order, then Plus entries for tracks not already in it
    pls = {}
    for l in get("PL"):
        depth, kind, name, *rest = l.split("|")
        assert name not in pls, (label, "playlist listed twice", name)
        pls[name] = (kind, rest)
    for pid, folder, name, members in lists:
        from_pdb = [m for m in members if m in pdb_set]
        from_plus = [m for m in members if m in plus_set and m not in from_pdb]
        want_titles = [every[m]["title"] for m in from_pdb + from_plus]
        assert name in pls and pls[name][0] == "list", (label, name)
        assert pls[name][1] == want_titles, (label, name, pls[name][1][:5], want_titles[:5])
    folders = {f"Folder {f:04d}" for f in range(max(1, s["playlists"] // 20))}
    assert {n for n, (k, _) in pls.items() if k == "folder"} == folders, label
    hist = {"|".join(l.split("|")[:3]): l.split("|")[3:] for l in get("HIST")}
    pdb_h = [every[i]["title"] for i in list(pdb_ids)[:20]]
    plus_h = [every[i]["title"] for i in list(plus_ids)[:20] if every[i]["title"] not in pdb_h]
    if pdb_ids or plus_ids:
        assert hist.get("0|list|HISTORY 001") == pdb_h + plus_h, (label, hist.keys())
    # MY TAG: Plus tags on Plus-only rows (the export rows keep the export's, none here)
    tags = {t.split("|")[1]: int(t.split("|")[2]) for t in get("TAG")}
    only = plus_set - pdb_set
    if plus_ids:
        assert tags.get("Warmup", 0) == sum(1 for i in only if i % 3 == 0 and i % 2 == 0), (label, tags)
        assert tags.get("Peak", 0) == sum(1 for i in only if i % 3 == 0 and i % 2 == 1), (label, tags)
    search = {q.split("|")[0]: int(q.split("|")[1]) for q in get("SEARCH")}
    assert search["Track"] == len(union) and search["zzzz"] == 0, (label, search)
    return len(union)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    out = a.out.resolve()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    units = [root / "shell" / n for n in SHELL_SOURCES] + [root / "shell_library.c", root / "usb_folders.c", root / "usb_file_info.c", root / "shell_playlists.c",
             root / "pdb" / "pdb.c", root / "onelib" / "onelib.c", root / "onelib" / "onelib_crypto.c",
             root / "tests" / "test_library_plus.c"]
    binary = out / "test-library-plus"
    b = subprocess.run(PREFIX + ["gcc", "-std=gnu11", "-O1", "-g", "-UNDEBUG", "-fsanitize=address,undefined",
                                 "-fno-sanitize-recover=all", "-pthread", "-I" + linux(root), *map(linux, units), "-lm",
                                 "-o", linux(binary)], capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert b.returncode == 0, b.stdout + b.stderr
    cases = [
        ("pdb-only", "1-300", "none", []),
        ("same", "1-300", "1-300", []),
        ("plus-more", "1-300", "1-800", []),
        ("pdb-more", "1-800", "1-300", []),
        ("disjoint", "1-300", "301-600", []),
        ("plus-only", "none", "1-400", []),
        ("wal-only", "1-100", "1-500", ["--wal", "1.0"]),
    ]
    make = [sys.executable, str(root / "onelib" / "make_pair.py")]
    for label, pdb, plus, extra in cases:
        stick = out / label
        if plus == "none":
            subprocess.run(make + [str(stick), "--pdb", pdb, "--plus", "1-1"] + extra, check=True, capture_output=True)
            for name in ("exportLibrary.db", "exportLibrary.db-wal"):
                (stick / "PIONEER" / "rekordbox" / name).unlink(missing_ok=True)
        else:
            subprocess.run(make + [str(stick), "--pdb", pdb, "--plus", plus, "--universe",
                                   str(max(make_pair.ranges(pdb) + make_pair.ranges(plus)))] + extra,
                           check=True, capture_output=True)
        lines = run_case(binary, stick)
        n = check(lines, make_pair.ranges(pdb), [] if plus == "none" else make_pair.ranges(plus), label)
        missing = [l for l in lines if l.startswith("MISSING")]
        print(f"PASS {label}: {n} tracks once each; {missing[0] if missing else 'no Plus file'}")
    # The same-tracks stick through the cheap path: nothing merged, nothing added.
    lines = run_case(binary, out / "same", ["--same-check"])
    assert "MISSING 0" in lines and any(l.startswith("COUNT 300 plus 0") for l in lines), lines[:3]
    print("PASS same, check only: MISSING 0, nothing added")
    # Broken Plus files: the export's listing stays as the export alone gives it.
    shutil.copytree(out / "plus-more", out / "plus-more-export")
    for name in ("exportLibrary.db", "exportLibrary.db-wal"):
        (out / "plus-more-export" / "PIONEER" / "rekordbox" / name).unlink(missing_ok=True)
    base = run_case(binary, out / "plus-more-export")
    for label, mutate in (("wrong-key", None), ("truncated", "truncate"), ("damaged", "flip")):
        stick = out / label
        if label == "wrong-key":
            subprocess.run(make + [str(stick), "--pdb", "1-300", "--plus", "1-800", "--passphrase", "nope"],
                           check=True, capture_output=True)
        else:
            shutil.copytree(out / "plus-more", stick)
            db = stick / "PIONEER" / "rekordbox" / "exportLibrary.db"
            data = bytearray(db.read_bytes())
            if mutate == "truncate":
                data = data[: len(data) - 100]
            else:
                (stick / "PIONEER" / "rekordbox" / "exportLibrary.db-wal").unlink()
                data[-3000] ^= 0x55
            db.write_bytes(bytes(data))
        lines = run_case(binary, stick)
        code = [l for l in lines if l.startswith("PLUSREAD")][0]
        assert not code.startswith("PLUSREAD 0"), (label, code)
        strip = lambda ls: [l for l in ls if not l.startswith(("PLUSREAD", "MISSING"))]
        assert strip(lines) == strip(base), label
        print(f"PASS {label}: {code}; the export's 300 tracks and lists unchanged")
    print("verify_library_plus: PASS")


if __name__ == "__main__":
    main()
