"""Synthetic rekordbox exports shaped like a real large library (GitHub #8): side tables in the proportions of a
19,500-track export (about 8,000 artists, 5,200 albums, 6,500 artwork rows, genres, keys, labels, colours,
playlists and history), about 8.5 track rows a page as in a real export, every page filled as rekordbox fills it (rows run into the unused rest of the last
row-index group), and a share of tracks without an artist, album or genre. Made-up names only; deterministic.

Usage: python make_large_export.py OUT.pdb --tracks 19500 [--seed 1]"""
from pathlib import Path
import argparse
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_fixture as fx

PAGE = 4096

def shape(tracks):
    """Side-table sizes in the proportions of the issue's 19,500-track export."""
    k = tracks / 19500.0
    return dict(artists=max(1, round(8000 * k)), albums=max(1, round(5200 * k)), artwork=max(1, round(6500 * k)),
                genres=max(1, round(420 * k)), labels=max(1, round(1900 * k)), keys=24 if tracks >= 24 else tracks,
                playlists=max(1, round(600 * k)), history=max(1, round(120 * k)))

class Rng:
    """xorshift32: the same export on every host."""
    def __init__(self, seed):
        self.s = (seed * 2654435761) & 0xffffffff or 1
    def next(self):
        s = self.s
        s ^= (s << 13) & 0xffffffff; s ^= s >> 17; s ^= (s << 5) & 0xffffffff
        self.s = s
        return s
    def below(self, n):
        return self.next() % n

WORDS = ["Night", "Deep", "Sun", "River", "Echo", "Velvet", "Static", "Gold", "Mirror", "Pulse", "Signal", "North",
         "Ember", "Glass", "Wild", "Shadow", "Neon", "Drift", "Silver", "Storm", "Lunar", "Ocean", "Fever", "Prism"]

def name(rng, prefix, i):
    return f"{prefix} {WORDS[rng.below(len(WORDS))]} {WORDS[rng.below(len(WORDS))]} {i:05d}"

def track_row(t):
    row = bytearray(0x88)
    for at, fmt, value in [
        (0, "H", 0x24), (8, "I", 44100), (0x1c, "I", t["artwork"]), (0x20, "I", t["key"]),
        (0x28, "I", t["label"]), (0x30, "I", 320), (0x34, "I", t["number"]), (0x38, "I", t["bpm"]),
        (0x3c, "I", t["genre"]), (0x40, "I", t["album"]), (0x44, "I", t["artist"]),
        (0x48, "I", t["id"]), (0x54, "H", t["duration"]), (0x58, "B", t["color"]), (0x59, "B", t["rating"]),
    ]:
        fx.put(row, at, fmt, value)
    for i in range(21):
        value = {10: t["date"], 14: t["anlz"], 16: t["date"], 17: t["title"], 18: t["comment"], 19: t["file"], 20: t["path"]}.get(i, "")
        fx.put(row, 0x5e + i * 2, "H", len(row))
        row += fx.string(value)
    return bytes(row)

def heap_end(count):
    full, part = divmod(count, 16)
    return PAGE - full * 36 - (4 + part * 2 if part else 0)

def pack(rows):
    """Rows into pages, each filled up to where rekordbox lets its heap end."""
    groups, cur, used = [], [], 0
    for r in rows:
        if cur and 40 + used + len(r) > heap_end(len(cur) + 1):
            groups.append(cur); cur, used = [], 0
        cur.append(r); used += len(r)
    if cur:
        groups.append(cur)
    return groups

def make_shaped(tracks, seed=1, no_artist_every=7):
    """tracks tracks; every no_artist_every-th track has no artist, album or genre (ids 0)."""
    s = shape(tracks)
    rng = Rng(seed)
    pages = [bytearray(PAGE)]
    tables = []
    def chain(kind, rows):
        first = len(pages)
        pages.append(fx.page(first, kind, [], first + 1, index=True))
        groups = pack(rows) or [[]]
        for i, g in enumerate(groups):
            number = len(pages)
            pages.append(fx.page(number, kind, g, 0 if i + 1 == len(groups) else number + 1, tail=True))
        tables.append((kind, first, len(pages) - 1))
    rows = []
    for i in range(tracks):
        blank = no_artist_every and i % no_artist_every == no_artist_every - 1
        artist = 0 if blank else 1 + rng.below(s["artists"])
        album = 0 if blank else 1 + rng.below(s["albums"])
        title = name(rng, "Track", i + 1)
        rows.append(track_row(dict(
            id=i + 1, title=title, artist=artist, album=album, genre=0 if blank else 1 + rng.below(s["genres"]),
            key=1 + rng.below(s["keys"]), label=1 + rng.below(s["labels"]), color=rng.below(9),
            artwork=1 + rng.below(s["artwork"]), bpm=8000 + rng.below(9000), duration=120 + rng.below(480),
            rating=rng.below(6), number=1 + rng.below(20), date=f"20{10 + rng.below(16):02d}-{1 + rng.below(12):02d}-{1 + rng.below(28):02d}",
            anlz=f"/PIONEER/USBANLZ/P{rng.below(0x1000):03X}/{rng.next():08X}/ANLZ0000.DAT",
            comment="c" * rng.below(280), file=f"{title}.mp3", path=f"/Contents/Artist {artist:05d}/Album {album:05d}/{title}.mp3")))
    chain(0, rows)
    chain(1, [fx.named(1, g + 1, name(rng, "Genre", g + 1)) for g in range(s["genres"])])
    chain(2, [fx.named(2, a + 1, name(rng, "Artist", a + 1)) for a in range(s["artists"])])
    chain(3, [fx.named(3, a + 1, name(rng, "Album", a + 1)) for a in range(s["albums"])])
    chain(4, [fx.named(4, l + 1, name(rng, "Label", l + 1)) for l in range(s["labels"])])
    chain(5, [fx.named(5, k + 1, f"{k % 12 + 1}{'AB'[k // 12 % 2]}") for k in range(s["keys"])])
    chain(6, [fx.named(6, c + 1, n) for c, n in enumerate(["Pink", "Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple"])])
    # Playlists: a folder per 20 playlists, each playlist 30-80 tracks.
    folders = max(1, s["playlists"] // 20)
    tree = [fx.playlist(100000 + f, 0, f, 1, f"Folder {f:04d}") for f in range(folders)]
    entries = []
    for p in range(s["playlists"]):
        pid = 1 + p
        tree.append(fx.playlist(pid, 100000 + p % folders, p, 0, name(rng, "Playlist", pid)))
        for order in range(30 + rng.below(51)):
            entries.append(struct.pack("<III", order + 1, 1 + rng.below(tracks), pid))
    chain(7, tree)
    chain(8, entries)
    hist, hentries = [], []
    for h in range(s["history"]):
        hid = 1 + h
        hist.append(fx.named(11, hid, f"HISTORY {hid:03d}"))
        for order in range(10 + rng.below(30)):
            hentries.append(struct.pack("<III", 1 + rng.below(tracks), hid, order + 1))
    chain(11, hist)
    chain(12, hentries)
    chain(13, [fx.named(13, a + 1, f"/PIONEER/Artwork/{a // 1000:05d}/a{a + 1}.jpg") for a in range(s["artwork"])])
    struct.pack_into("<III", pages[0], 4, PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("output", type=Path)
    p.add_argument("--tracks", type=int, default=19500)
    p.add_argument("--seed", type=int, default=1)
    a = p.parse_args()
    data = make_shaped(a.tracks, a.seed)
    a.output.write_bytes(data)
    s = shape(a.tracks)
    print(f"{a.output}: {len(data)} bytes, {len(data) // PAGE} pages, {a.tracks} tracks, " +
          ", ".join(f"{k} {v}" for k, v in s.items()))

if __name__ == "__main__":
    main()
