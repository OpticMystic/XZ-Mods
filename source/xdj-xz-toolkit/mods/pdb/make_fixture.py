"""Build deterministic DeviceSQL fixtures; no media or device access."""
from pathlib import Path
import argparse
import struct

PAGE = 4096

def put(row, offset, fmt, value):
    struct.pack_into("<" + fmt, row, offset, value)

def string(text, mode=None):
    if mode == "wide" or not text.isascii():
        raw = text.encode("utf-16-le")
        return b"\x90" + struct.pack("<H", len(raw) + 4) + b"\0" + raw
    raw = text.encode("ascii")
    if mode == "long" or len(raw) > 126:
        return b"\x40" + struct.pack("<H", len(raw) + 4) + b"\0" + raw
    return bytes([(len(raw) + 1) * 2 + 1]) + raw

def named(kind, ident, text, far=False):
    if kind in (2, 3):
        base, ident_at, near_at = (12 if far else 10, 4, 9) if kind == 2 else (24 if far else 22, 12, 21)
        row = bytearray(300 if far else base)
        put(row, 0, "H", (0x60 if kind == 2 else 0x80) | (4 if far else 0))
        put(row, ident_at, "I", ident)
        put(row, base - 2 if far else near_at, "H" if far else "B", len(row))
    elif kind == 6:
        row = bytearray(8)
        put(row, 5, "H", ident)
    else:
        row = bytearray(8 if kind == 5 else 4)
        put(row, 0, "I", ident)
        if kind == 5:
            put(row, 4, "I", ident)
    return bytes(row) + string(text)

TRACKS = [
    dict(id=101, title="Alpha Night", artist=1, album=10, genre=20, key=30, color=1,
         path="/Contents/Alpha Night.mp3", bpm=12800, duration=240, rating=5, number=1, artwork=40, autoload="ON",
         comment="Warm up, no vocals"),
    dict(id=202, title="Été 東京 🎵", artist=2, album=11, genre=21, key=31, color=2,
         path="/Contents/Été 東京 🎵.flac", bpm=12345, duration=301, rating=3, number=2, artwork=41,
         comment="mix → 夏 / énergie 7"),
    dict(id=303, title="beta " + "extended mix " * 12, artist=1, album=10, genre=20, key=30, color=1,
         path="/Contents/beta.wav", bpm=9000, duration=99, rating=0, number=3, artwork=0,
         comment="long note " * 40),
    dict(id=404, title="Straße", artist=999, album=0, genre=0, key=0, color=0,
         path="/Contents/Deep/Cuts/strasse.mp3", bpm=12800, duration=180, rating=4, number=4, artwork=0),
]

def track(t):
    row = bytearray(0x88)
    for at, fmt, value in [
        (0, "H", 0x24), (8, "I", 48000), (0x1c, "I", t["artwork"]), (0x20, "I", t["key"]),
        (0x28, "I", 50), (0x30, "I", 320), (0x34, "I", t["number"]), (0x38, "I", t["bpm"]),
        (0x3c, "I", t["genre"]), (0x40, "I", t["album"]), (0x44, "I", t["artist"]),
        (0x48, "I", t["id"]), (0x54, "H", t["duration"]), (0x58, "B", t["color"]), (0x59, "B", t["rating"]),
    ]:
        put(row, at, fmt, value)
    for i in range(21):
        value = {7: t.get("autoload", ""), 10: "2026-10-18", 14: "/PIONEER/USBANLZ/P001/00000001/ANLZ0000.DAT",
                 16: t.get("comment", ""), 17: t["title"], 20: t["path"]}.get(i, "")
        put(row, 0x5e + i * 2, "H", len(row))
        row += string(value, "long" if i == 20 and t["id"] == 101 else None)
    return row

def playlist(ident, parent, order, folder, text):
    return struct.pack("<IIIII", parent, 0, order, ident, folder) + string(text)

def heap_end(count):
    """Where rekordbox lets the row heap end: full row-index groups take 36 bytes, a partial last group only
    its 4 mask bytes and 2 per row (a rekordbox export's page with 106 rows ends its heap at byte 3856)."""
    full, part = divmod(count, 16)
    return PAGE - full * 36 - (4 + part * 2 if part else 0)

def page(number, kind, rows, next_page=0, deleted=(), index=False, tail=False):
    """tail: the rows may fill the unused rest of the last row-index group, as rekordbox fills full pages."""
    buf = bytearray(PAGE)
    struct.pack_into("<III", buf, 4, number, kind, next_page)
    put(buf, 24, "I", len(rows) | (len(rows) - len(deleted)) << 13)
    buf[27] = 0x40 if index else 0x24
    used = 40
    groups = (len(rows) + 15) // 16
    for slot, row in enumerate(rows):
        end = PAGE - slot // 16 * 36
        if slot not in deleted:
            flags, = struct.unpack_from("<H", buf, end - 4)
            put(buf, end - 4, "H", flags | 1 << (slot % 16))
        put(buf, end - 6 - slot % 16 * 2, "H", used - 40)
        assert used + len(row) <= (heap_end(len(rows)) if tail else PAGE - groups * 36)
        buf[used:used + len(row)] = row
        used += len(row)
    put(buf, 30, "H", used - 40)
    return buf

def make(corrupt=False, page_size=PAGE, metadata_stress=False):
    global PAGE
    PAGE = page_size
    pages = [bytearray(PAGE)]
    tables = []
    for kind, rows in [
        (0, [track(t) for t in TRACKS]),
        (1, [named(1, 20, "House"), named(1, 21, "Électronique")]),
        (2, [named(2, 1, "Night Artist"), named(2, 2, "Björk 日本", True)]),
        (3, [named(3, 10, "First Album"), named(3, 11, "夏 Album", True)]),
        (4, [named(4, 50, "Independent")]),
        (5, [named(5, 30, "8A"), named(5, 31, "F♯m")]),
        (6, [named(6, 1, "Red"), named(6, 2, "青")]),
        (7, [playlist(1000, 0, 1, 1, "Sets"), playlist(1001, 1000, 2, 1, "夏"),
             playlist(2000, 1000, 3, 0, "Opening"), playlist(2001, 1001, 1, 0, "日本"),
             playlist(2002, 0, 4, 0, "Empty")]),
        (8, [struct.pack("<III", order, tid, pid) for order, tid, pid in
             [(3, 101, 2000), (1, 202, 2000), (2, 303, 2000), (1, 202, 2001), (4, 101, 2000)]]),
        (11, [named(11, 3000, "HISTORY 001")]),
        (12, [struct.pack("<III", 202, 3000, 2), struct.pack("<III", 101, 3000, 1)]),
        (13, [named(13, 40, "/PIONEER/Artwork/a.jpg"), named(13, 41, "/PIONEER/Artwork/夏.jpg")]),
    ]:
        if metadata_stress and kind == 2:
            rows = [named(2, 1000 + i, 'Unused ' + str(i)) for i in range(60)] + rows + [named(2, 1, 'WRONG DUPLICATE')]
        first = len(pages)
        pages.append(page(first, kind, [], first + 1, index=True))
        # Deleted slots span two groups, including slot 16. Do not parse their garbage.
        if kind == 0:
            spaced = [b"\xfe"] * 18
            for slot, row in zip((0, 4, 16, 17), rows):
                spaced[slot] = row
            live = {0, 4, 16} if corrupt else {0, 4, 16, 17}
            pages.append(page(first + 1, kind, spaced, deleted=set(range(18)) - live))
            if corrupt:
                put(pages[-1], 12, "I", first + 2)
                bad_track = track(dict(TRACKS[0], id=9999))
                put(bad_track, 0x5e + 17 * 2, "H", 65535)
                # A valid row before a bad one must not escape page validation.
                pages.append(page(first + 2, kind, [track(dict(TRACKS[0], id=8888)), bad_track], first + 3))
                # Track 404 exists only after the bad page, proving recovery.
                pages.append(page(first + 3, kind, [track(TRACKS[-1])]))
        else:
            pages.append(page(first + 1, kind, rows))
        tables.append((kind, first, len(pages) - 1))
    struct.pack_into("<III", pages[0], 4, PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)

def packed_rows(build, count, pad):
    """count rows whose heap ends exactly where rekordbox lets it, past the whole-group bound: build(i, n) is
    row i, its text padded with n characters (pad for all but the last, which takes up the rest)."""
    rows = [build(i, pad) for i in range(count - 1)]
    room = heap_end(count) - 40 - sum(map(len, rows))
    last = next(r for r in (build(count - 1, n) for n in range(4000)) if len(r) == room)
    rows.append(last)
    assert sum(map(len, rows)) > PAGE - (count + 15) // 16 * 36 - 40, "must cross the whole-group bound"
    return rows

def make_packed():
    """Tracks, genres, albums and artwork each on one page filled as rekordbox fills a page: the last row of
    each runs into the unused rest of the last row-index group. Every track names its genre, album and
    artwork, so a reader that rejects any of these pages loses tracks or their names."""
    global PAGE
    PAGE = 4096
    pages = [bytearray(PAGE)]
    tables = []
    def track_row(i, n):
        return track(dict(id=5001 + i, title="Packed " + "x" * n, artist=0, album=7001 + i, genre=6001 + i,
                          key=0, color=0, path=f"/Contents/packed-{i}.mp3", bpm=12000, duration=200,
                          rating=0, number=i, artwork=8001 + i))
    # 15 track rows: a partial first group, the heap 2 bytes past the whole-group bound; 17 name rows: one
    # full group and one row, 30 bytes past it.
    for kind, rows in [
        (0, packed_rows(track_row, 15, 20)),
        (1, packed_rows(lambda i, n: named(1, 6001 + i, "Genre " + "g" * n), 17, 200)),
        (3, packed_rows(lambda i, n: named(3, 7001 + i, "Album " + "a" * n), 17, 190)),
        (13, packed_rows(lambda i, n: named(13, 8001 + i, "/PIONEER/Artwork/" + "p" * n + ".jpg"), 17, 180)),
    ]:
        first = len(pages)
        pages.append(page(first, kind, [], first + 1, index=True))
        pages.append(page(first + 1, kind, rows, tail=True))
        tables.append((kind, first, first + 1))
    struct.pack_into("<III", pages[0], 4, PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)

def tag_row(index, ident, category, position, name, is_category=False):
    """An exportExt.pdb tag row as rekordbox writes them (Crate Digger tag_row; checked against rekordbox's own
    default tag rows): subtype 0x0680, index in steps of 0x20, the name at +0x1f, an empty string after it."""
    row = bytearray(0x1f)
    put(row, 0, "H", 0x0680); put(row, 2, "H", index * 0x20)
    put(row, 0x0c, "I", category); put(row, 0x10, "I", position); put(row, 0x14, "I", ident)
    put(row, 0x18, "I", 0x01000000 if is_category else 0)
    row[0x1c] = 3; row[0x1d] = 0x1f
    row += string(name)
    row[0x1e] = len(row)
    return bytes(row + b"\x03")

# MY TAG fixture: rekordbox's three default categories, tags with made-up ids, and links to TRACKS' ids.
EXT_CATEGORIES = [(1, 0, "Genre"), (2, 1, "Components"), (3, 2, "Situation")]
EXT_TAGS = [(0x7a000101, 1, 0, "House"), (0x7a000102, 1, 1, "Techno"), (0x7a000201, 2, 0, "Vocal"),
            (0x7a000202, 2, 1, "Synth"), (0x7a000301, 3, 0, "Peak Time"), (0x7a000302, 3, 1, "Warm Up")]
EXT_LINKS = {101: [0x7a000101, 0x7a000201, 0x7a000301], 202: [0x7a000102, 0x7a000201], 303: [0x7a000101, 0x7a000202],
             404: [0x7a000102, 0x7a000301]}

def make_ext(categories=EXT_CATEGORIES, tags=EXT_TAGS, links=EXT_LINKS):
    """exportExt.pdb with the MY TAG tables: 3 tags (categories and tags) and 4 tag-track links."""
    global PAGE
    PAGE = 4096
    pages = [bytearray(PAGE)]
    tables = []
    rows = [tag_row(i, ident, 0, pos, name, True) for i, (ident, pos, name) in enumerate(categories)]
    rows += [tag_row(len(rows) + i, ident, cat, pos, name) for i, (ident, cat, pos, name) in enumerate(tags)]
    pairs = [struct.pack("<IIII", 0, track, tag, 3) for track, ids in links.items() for tag in ids]
    for kind, content in [(3, rows), (4, pairs)]:
        first = len(pages)
        pages.append(page(first, kind, [], first + 1, index=True))
        pages.append(page(first + 1, kind, content))
        tables.append((kind, first, first + 1))
    struct.pack_into("<III", pages[0], 4, PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)

def make_many(count, artists=500, albums=900, genres=40, artwork=False):
    """A large library: count tracks with made-up names, 8 track rows a page, for arena and time limits.
    artwork: track n has the cover /PIONEER/Artwork/<n - 1, five digits>.jpg."""
    global PAGE
    PAGE = 4096
    pages = [bytearray(PAGE)]
    tables = []
    def chain(kind, rows, per):
        first = len(pages)
        pages.append(page(first, kind, [], first + 1, index=True))
        for i in range(0, len(rows), per):
            number = len(pages)
            pages.append(page(number, kind, rows[i:i + per], 0 if i + per >= len(rows) else number + 1))
        tables.append((kind, first, len(pages) - 1))
    chain(0, [track(dict(id=i + 1, title=f"Large library track {i:06d}", artist=1 + i % artists,
                         album=1 + i % albums, genre=1 + i % genres, key=1 + i % 24, color=i % 9,
                         path=f"/Contents/Artist {i % artists}/Album {i % albums}/{i:06d}.mp3", bpm=9000 + i % 9000,
                         duration=200 + i % 200, rating=i % 6, number=i % 20, artwork=i + 1 if artwork else 0)) for i in range(count)], 8)
    chain(1, [named(1, g + 1, f"Genre {g}") for g in range(genres)], 60)
    chain(2, [named(2, a + 1, f"Artist name {a}") for a in range(artists)], 60)
    chain(3, [named(3, a + 1, f"Album name {a}") for a in range(albums)], 50)
    chain(5, [named(5, k + 1, f"{k % 12 + 1}{'AB'[k // 12]}") for k in range(24)], 60)
    if artwork:
        chain(13, [named(13, i + 1, f"/PIONEER/Artwork/{i:05d}.jpg") for i in range(count)], 60)
    struct.pack_into("<III", pages[0], 4, PAGE, len(tables), len(pages))
    for i, (kind, first, last) in enumerate(tables):
        struct.pack_into("<IIII", pages[0], 28 + i * 16, kind, 0, first, last)
    return b"".join(pages)

def make_edges():
    """Third-party exporter edges sharing one data page with a normal sibling track:
    short-ASCII byte > 127 (ISO-8859-1), odd UTF-16 byte length, rating > 5, and track subtype != 0x24.
    None of these may drop the page or its sibling tracks."""
    global PAGE
    PAGE = 4096
    pages = [bytearray(PAGE)]
    def track_with_raw_title(ident, title_bytes, rating=3, subtype=0x24):
        row = bytearray(0x88)
        for at, fmt, value in [
            (0, "H", subtype), (8, "I", 44100), (0x1c, "I", 0), (0x20, "I", 0),
            (0x28, "I", 0), (0x30, "I", 320), (0x34, "I", ident), (0x38, "I", 12400),
            (0x3c, "I", 0), (0x40, "I", 0), (0x44, "I", 0), (0x48, "I", ident),
            (0x54, "H", 180), (0x58, "B", 0), (0x59, "B", rating),
        ]:
            put(row, at, fmt, value)
        for i in range(21):
            put(row, 0x5e + i * 2, "H", len(row))
            if i == 17:
                row += title_bytes
            elif i == 10:
                row += string("2026-11-28")
            elif i == 14:
                row += string("/PIONEER/USBANLZ/P001/00000001/ANLZ0000.DAT")
            elif i == 20:
                row += string(f"/Contents/edge-{ident}.mp3")
            else:
                row += string("")
        return row
    # 7001: normal sibling; 7002: short-ASCII Latin-1 ("Caf\xe9"); 7003: odd UTF-16LE ("Hi" + stray 0x7f);
    # 7004: rating > 5 (9, clamped to 5); 7005: track subtype != 0x24 (0x0028); 7006: long-ASCII byte > 127.
    short_latin1 = bytes([(4 + 1) * 2 + 1]) + b"Caf\xe9"
    odd_utf16 = b"\x90" + struct.pack("<H", 4 + 5) + b"\x00" + "Hi".encode("utf-16-le") + b"\x7f"
    long_latin1 = b"\x40" + struct.pack("<H", 4 + 5) + b"\x00" + b"Na\xefve"
    rows = [
        track_with_raw_title(7001, string("Sibling Track"), rating=4, subtype=0x24),
        track_with_raw_title(7002, short_latin1, rating=2, subtype=0x24),
        track_with_raw_title(7003, odd_utf16, rating=1, subtype=0x24),
        track_with_raw_title(7004, string("Overrated"), rating=9, subtype=0x24),
        track_with_raw_title(7005, string("Alt Subtype"), rating=5, subtype=0x0028),
        track_with_raw_title(7006, long_latin1, rating=255, subtype=0x0124),
    ]
    pages.append(page(1, 0, [], 2, index=True))
    pages.append(page(2, 0, rows))
    struct.pack_into("<III", pages[0], 4, PAGE, 1, len(pages))
    struct.pack_into("<IIII", pages[0], 28, 0, 0, 1, 2)
    return b"".join(pages)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--corrupt", action="store_true")
    parser.add_argument("--packed", action="store_true")
    parser.add_argument("--edges", action="store_true")
    parser.add_argument("--ext", action="store_true", help="exportExt.pdb with MY TAGs")
    args = parser.parse_args()
    args.output.write_bytes(make_ext() if args.ext else make_packed() if args.packed else make_edges() if args.edges else make(args.corrupt))

if __name__ == "__main__":
    main()
