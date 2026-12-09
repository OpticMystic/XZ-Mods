# SPDX-License-Identifier: MIT
"""Synthetic sticks with both rekordbox libraries: export.pdb (Device Library, shaped like mods/pdb/make_large_export.py)
and exportLibrary.db (Device Library Plus, SQLCipher 4 with rekordbox 7's schema), over one numbered set of tracks.
Track i is the same file in both (same path, title, artist ...); each library lists the tracks it is given, so the
two can list the same tracks, overlapping ones or none in common. Made-up names only; deterministic.

    python make_pair.py OUT --pdb 1-19500 --plus 1-20000 [--wal 0.5] [--seed 1] [--universe N]

OUT gets PIONEER/rekordbox/export.pdb (omitted with --pdb none) and exportLibrary.db (+ -wal: --wal is the share of
the Plus tracks left in the uncheckpointed WAL, as rekordbox leaves a fresh export; 0 = none) and a manifest.json
(both track lists, by number). Generation needs sqlcipher3 (pip install sqlcipher3-wheels)."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "pdb"))
sys.path.insert(0, str(HERE.parent.parent))
import make_fixture as fx  # noqa: E402
import make_large_export as big  # noqa: E402

# rekordbox 7's own DDL (builder/tests/fixtures/onelibrary/rekordbox7-sample), the tables a player reads.
SCHEMA = [
    'CREATE TABLE album (\n\talbum_id INTEGER NOT NULL, \n\tname VARCHAR, \n\tartist_id INTEGER, \n\timage_id INTEGER, \n\t"isComplation" INTEGER, \n\t"nameForSearch" VARCHAR, \n\tPRIMARY KEY (album_id)\n)',
    'CREATE TABLE artist (\n\tartist_id INTEGER NOT NULL, \n\tname VARCHAR, \n\t"nameForSearch" VARCHAR, \n\tPRIMARY KEY (artist_id)\n)',
    'CREATE TABLE color (\n\tcolor_id INTEGER NOT NULL, \n\tname VARCHAR, \n\tPRIMARY KEY (color_id)\n)',
    'CREATE TABLE content (\n\tcontent_id INTEGER NOT NULL, \n\ttitle VARCHAR, \n\t"titleForSearch" VARCHAR, \n\tsubtitle VARCHAR, \n\tbpmx100 INTEGER, \n\tlength INTEGER, \n\t"trackNo" INTEGER, \n\t"discNo" INTEGER, \n\tartist_id_artist INTEGER, \n\tartist_id_remixer INTEGER, \n\t"artist_id_originalArtist" INTEGER, \n\tartist_id_composer INTEGER, \n\tartist_id_lyricist INTEGER, \n\talbum_id INTEGER, \n\tgenre_id INTEGER, \n\tlabel_id INTEGER, \n\tkey_id INTEGER, \n\tcolor_id INTEGER, \n\timage_id INTEGER, \n\t"djComment" VARCHAR, \n\trating INTEGER, \n\t"releaseYear" INTEGER, \n\t"releaseDate" VARCHAR, \n\t"dateCreated" VARCHAR, \n\t"dateAdded" VARCHAR, \n\tpath VARCHAR, \n\t"fileName" VARCHAR, \n\t"fileSize" INTEGER, \n\t"fileType" INTEGER, \n\tbitrate INTEGER, \n\t"bitDepth" INTEGER, \n\t"samplingRate" INTEGER, \n\tisrc VARCHAR, \n\t"djPlayCount" INTEGER, \n\t"isHotCueAutoLoadOn" INTEGER, \n\t"isKuvoDeliverStatusOn" INTEGER, \n\t"kuvoDeliveryComment" VARCHAR, \n\t"masterDbId" INTEGER, \n\t"masterContentId" INTEGER, \n\t"analysisDataFilePath" VARCHAR, \n\t"analysedBits" INTEGER, \n\t"contentLink" INTEGER, \n\t"hasModified" INTEGER, \n\t"cueUpdateCount" INTEGER, \n\t"analysisDataUpdateCount" INTEGER, \n\t"informationUpdateCount" INTEGER, \n\tPRIMARY KEY (content_id)\n)',
    'CREATE TABLE genre (\n\tgenre_id INTEGER NOT NULL, \n\tname VARCHAR, \n\tPRIMARY KEY (genre_id)\n)',
    'CREATE TABLE history (\n\thistory_id INTEGER NOT NULL, \n\t"sequenceNo" INTEGER, \n\tname VARCHAR, \n\tattribute INTEGER, \n\thistory_id_parent INTEGER, \n\tPRIMARY KEY (history_id)\n)',
    'CREATE TABLE history_content (\n\thistory_id INTEGER NOT NULL, \n\tcontent_id INTEGER NOT NULL, \n\t"sequenceNo" INTEGER NOT NULL\n)',
    'CREATE TABLE image (\n\timage_id INTEGER NOT NULL, \n\tpath VARCHAR, \n\tPRIMARY KEY (image_id)\n)',
    'CREATE TABLE key (\n\tkey_id INTEGER NOT NULL, \n\tname VARCHAR, \n\tPRIMARY KEY (key_id)\n)',
    'CREATE TABLE label (\n\tlabel_id INTEGER NOT NULL, \n\tname VARCHAR, \n\tPRIMARY KEY (label_id)\n)',
    'CREATE TABLE "myTag" (\n\t"myTag_id" INTEGER NOT NULL, \n\t"sequenceNo" INTEGER, \n\tname VARCHAR, \n\tattribute INTEGER, \n\t"myTag_id_parent" INTEGER, \n\tPRIMARY KEY ("myTag_id")\n)',
    'CREATE TABLE "myTag_content" (\n\t"myTag_id" INTEGER NOT NULL, \n\tcontent_id INTEGER NOT NULL\n)',
    'CREATE TABLE playlist (\n\tplaylist_id INTEGER NOT NULL, \n\t"sequenceNo" INTEGER, \n\tname VARCHAR, \n\timage_id INTEGER, \n\tattribute INTEGER, \n\tplaylist_id_parent INTEGER, \n\tPRIMARY KEY (playlist_id)\n)',
    'CREATE TABLE playlist_content (\n\tplaylist_id INTEGER NOT NULL, \n\tcontent_id INTEGER NOT NULL, \n\t"sequenceNo" INTEGER NOT NULL\n)',
    'CREATE TABLE property (\n\t"deviceName" VARCHAR, \n\t"dbVersion" VARCHAR, \n\t"numberOfContents" INTEGER, \n\t"createdDate" VARCHAR, \n\t"backGroundColorType" INTEGER, \n\t"myTagMasterDBID" INTEGER\n)',
]
COLORS = ["Pink", "Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple"]
PLUS_ID_OFFSET = 7  # Plus content ids differ from the export's track ids: the two are matched by path only


def ranges(text: str) -> list[int]:
    if text in ("", "none"):
        return []
    out = []
    for part in text.split(","):
        a, _, b = part.partition("-")
        out.extend(range(int(a), int(b or a) + 1))
    return out


def track(i: int, s: dict, seed: int) -> dict:
    """Track number i, the same in every library made from the same seed and universe."""
    rng = big.Rng(seed * 7919 + i * 104729 + 1)
    blank = i % 7 == 0
    artist = 0 if blank else 1 + rng.below(s["artists"])
    album = 0 if blank else 1 + rng.below(s["albums"])
    title = big.name(rng, "Track", i)
    return dict(id=i, title=title, artist=artist, album=album, genre=0 if blank else 1 + rng.below(s["genres"]),
                key=1 + rng.below(s["keys"]), label=1 + rng.below(s["labels"]), color=rng.below(9),
                artwork=1 + rng.below(s["artwork"]), bpm=8000 + rng.below(9000), duration=120 + rng.below(480),
                rating=rng.below(6), number=1 + rng.below(20),
                date=f"20{10 + rng.below(16):02d}-{1 + rng.below(12):02d}-{1 + rng.below(28):02d}",
                anlz=f"/PIONEER/USBANLZ/P{i % 0x1000:03X}/{i:08X}/ANLZ0000.DAT", comment="c" * rng.below(120),
                file=f"{title}.mp3", path=f"/Contents/Artist {artist:05d}/Album {album:05d}/{title}.mp3")


def names(s: dict, seed: int) -> dict:
    rng = big.Rng(seed + 99)
    return dict(genre=[big.name(rng, "Genre", g + 1) for g in range(s["genres"])],
                artist=[big.name(rng, "Artist", a + 1) for a in range(s["artists"])],
                album=[big.name(rng, "Album", a + 1) for a in range(s["albums"])],
                label=[big.name(rng, "Label", a + 1) for a in range(s["labels"])],
                key=[f"{k % 12 + 1}{'AB'[k // 12 % 2]}" for k in range(s["keys"])])


def playlists(s: dict, universe: int, seed: int) -> list[tuple[int, int, str, list[int]]]:
    """(id, folder, name, track numbers) over the universe; each library keeps the tracks it lists."""
    rng = big.Rng(seed + 7)
    out = []
    for p in range(max(1, s["playlists"])):
        members = [1 + rng.below(universe) for _ in range(10 + rng.below(40))]
        out.append((1 + p, p % max(1, s["playlists"] // 20), f"Playlist {p + 1:04d}", list(dict.fromkeys(members))))
    return out


def make_pdb(tracks: list[dict], nm: dict, s: dict, lists, universe: int) -> bytes:
    pages = [bytearray(big.PAGE)]
    tables = []

    def chain(kind, rows):
        first = len(pages)
        pages.append(fx.page(first, kind, [], first + 1, index=True))
        groups = big.pack(rows) or [[]]
        for i, g in enumerate(groups):
            number = len(pages)
            pages.append(fx.page(number, kind, g, 0 if i + 1 == len(groups) else number + 1, tail=True))
        tables.append((kind, first, len(pages) - 1))
    chain(0, [big.track_row(t) for t in tracks])
    chain(1, [fx.named(1, g + 1, n) for g, n in enumerate(nm["genre"])])
    chain(2, [fx.named(2, a + 1, n) for a, n in enumerate(nm["artist"])])
    chain(3, [fx.named(3, a + 1, n) for a, n in enumerate(nm["album"])])
    chain(4, [fx.named(4, a + 1, n) for a, n in enumerate(nm["label"])])
    chain(5, [fx.named(5, k + 1, n) for k, n in enumerate(nm["key"])])
    chain(6, [fx.named(6, c + 1, n) for c, n in enumerate(COLORS)])
    have = {t["id"] for t in tracks}
    folders = max(1, s["playlists"] // 20)
    tree = [fx.playlist(100000 + f, 0, f, 1, f"Folder {f:04d}") for f in range(folders)]
    entries = []
    for pid, folder, name, members in lists:
        tree.append(fx.playlist(pid, 100000 + folder, pid, 0, name))
        for order, m in enumerate(m for m in members if m in have):
            entries.append(struct.pack("<III", order + 1, m, pid))
    chain(7, tree)
    chain(8, entries)
    chain(11, [fx.named(11, 1, "HISTORY 001")])
    chain(12, [struct.pack("<III", t["id"], 1, n + 1) for n, t in enumerate(tracks[:20])])
    chain(13, [fx.named(13, a + 1, f"/PIONEER/Artwork/{a // 1000:05d}/a{a + 1}.jpg") for a in range(s["artwork"])])
    struct.pack_into("<III", pages[0], 4, big.PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)


def make_plus(folder: Path, tracks: list[dict], nm: dict, s: dict, lists, wal_share: float, passphrase: str) -> None:
    from sqlcipher3 import dbapi2 as sqlcipher
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "exportLibrary.db"
        db = sqlcipher.connect(str(path), isolation_level=None)
        db.execute(f"PRAGMA key = '{passphrase}'")
        db.execute("PRAGMA cipher_compatibility = 4")
        db.execute("PRAGMA journal_mode = WAL")
        db.execute("PRAGMA wal_autocheckpoint = 0")
        db.execute("BEGIN")
        for statement in SCHEMA:
            db.execute(statement)
        for table, rows in (("genre", nm["genre"]), ("label", nm["label"]), ("key", nm["key"])):
            db.executemany(f"INSERT INTO {table} VALUES (?, ?)", [(i + 1, n) for i, n in enumerate(rows)])
        db.executemany("INSERT INTO artist VALUES (?, ?, ?)", [(i + 1, n, n.upper()) for i, n in enumerate(nm["artist"])])
        db.executemany("INSERT INTO album VALUES (?, ?, NULL, NULL, 0, ?)", [(i + 1, n, n.upper()) for i, n in enumerate(nm["album"])])
        db.executemany("INSERT INTO color VALUES (?, ?)", [(i + 1, n) for i, n in enumerate(COLORS)])
        db.executemany("INSERT INTO myTag VALUES (?, ?, ?, ?, ?)",
                       [(1, 0, "Genre", 1, 0), (2, 1, "Components", 1, 0), (10, 0, "Warmup", 0, 1), (11, 1, "Peak", 0, 1)])
        db.execute("INSERT INTO property VALUES ('SYNTHETIC', '1000', ?, '2026-11-30', 0, 0)", (len(tracks),))
        db.execute("COMMIT")
        db.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        split = len(tracks) - int(len(tracks) * wal_share)
        have = {t["id"] for t in tracks}

        def content(t):
            return (t["id"] + PLUS_ID_OFFSET, t["title"], t["title"].upper(), None, t["bpm"], t["duration"], t["number"], 0,
                    t["artist"] or None, None, None, None, None, t["album"] or None, t["genre"] or None, t["label"],
                    t["key"], t["color"] or None, None, t["comment"], t["rating"], None, None, t["date"], t["date"],
                    t["path"], t["file"], 1000000 + t["id"], 1, 320, 16, 44100, None, 0, 1 if t["id"] % 5 == 0 else 0,
                    0, None, 1, t["id"], t["anlz"], 41, 0, 0, 0, 0, 0)
        marks = ",".join("?" * 46)
        for first, part in ((True, tracks[:split]), (False, tracks[split:])):
            if not part:
                continue
            db.execute("BEGIN")
            db.executemany(f"INSERT INTO content VALUES ({marks})", [content(t) for t in part])
            db.executemany("INSERT INTO myTag_content VALUES (?, ?)",
                           [(10 + t["id"] % 2, t["id"] + PLUS_ID_OFFSET) for t in part if t["id"] % 3 == 0])
            db.execute("COMMIT")
            if first and wal_share:
                db.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        db.execute("BEGIN")
        folders = max(1, s["playlists"] // 20)
        db.executemany("INSERT INTO playlist VALUES (?, ?, ?, NULL, 1, 0)",
                       [(100000 + f, f, f"Folder {f:04d}") for f in range(folders)])
        for pid, parent, name, members in lists:
            db.execute("INSERT INTO playlist VALUES (?, ?, ?, NULL, 0, ?)", (pid, pid, name, 100000 + parent))
            db.executemany("INSERT INTO playlist_content VALUES (?, ?, ?)",
                           [(pid, m + PLUS_ID_OFFSET, n + 1) for n, m in enumerate(m for m in members if m in have)])
        db.execute("INSERT INTO history VALUES (1, 1, 'HISTORY 001', 0, 0)")
        db.executemany("INSERT INTO history_content VALUES (1, ?, ?)",
                       [(t["id"] + PLUS_ID_OFFSET, n + 1) for n, t in enumerate(tracks[:20])])
        db.execute("COMMIT")
        if not wal_share:
            db.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        folder.mkdir(parents=True, exist_ok=True)
        # Copy while the connection is open: closing the last connection checkpoints and deletes the WAL.
        for name in ("exportLibrary.db", "exportLibrary.db-wal"):
            if (Path(temp) / name).exists() and (name.endswith(".db") or wal_share):
                shutil.copyfile(Path(temp) / name, folder / name)
        db.close()


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("out", type=Path)
    p.add_argument("--pdb", default="1-100")
    p.add_argument("--plus", default="1-100")
    p.add_argument("--wal", type=float, default=0.5)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--universe", type=int, default=0)
    p.add_argument("--passphrase", default=None, help="another key (a 'wrong key' stick)")
    a = p.parse_args()
    pdb_ids, plus_ids = ranges(a.pdb), ranges(a.plus)
    universe = a.universe or max(pdb_ids + plus_ids + [1])
    s = big.shape(universe)
    nm = names(s, a.seed)
    lists = playlists(s, universe, a.seed)
    folder = a.out / "PIONEER" / "rekordbox"
    folder.mkdir(parents=True, exist_ok=True)
    every = {i: track(i, s, a.seed) for i in sorted(set(pdb_ids) | set(plus_ids))}
    if pdb_ids:
        (folder / "export.pdb").write_bytes(make_pdb([every[i] for i in pdb_ids], nm, s, lists, universe))
    if plus_ids:
        sys.path.insert(0, str(HERE.parent.parent))
        from builder import onelibrary
        make_plus(folder, [every[i] for i in plus_ids], nm, s, lists, a.wal,
                  a.passphrase if a.passphrase is not None else onelibrary._passphrase())
    (a.out / "manifest.json").write_text(json.dumps({"pdb": len(pdb_ids), "plus": len(plus_ids), "universe": universe,
                                                     "plus_id_offset": PLUS_ID_OFFSET}), encoding="utf-8")
    print(f"{a.out}: export.pdb {len(pdb_ids)} tracks, exportLibrary.db {len(plus_ids)} tracks (WAL share {a.wal})")


if __name__ == "__main__":
    main()
