"""Draw translations into the player's text table (mods/ui/l10n_data.h), or check them.

  python tools/xz_player_l10n.py fonts --fonts DIR    download the pinned Noto fonts (mods/ui/fonts/l10n-fonts.lock.json)
  python tools/xz_player_l10n.py check [--fonts DIR]  every text of localization/player-texts.json is in the table and fits
                                                      its box; with the fonts also that its pixels are what the text draws
  python tools/xz_player_l10n.py apply --fonts DIR    draw the texts that are new or were changed

The player has no Unicode fonts and no shaping: the table holds each translation as ready pixels, in two sizes, under
the English string the C code passes to xz_l10n_authored. The text itself is not in it, so localization/player-texts.json
keeps it. Only messages named there are touched; every other message keeps its pixels, which apply checks.

A text is one line of Noto Sans Regular (Arabic, JP, KR, SC, TC by locale), the largest size up to 12 and 20 px whose ink
is at most 12 and 20 px high, in 16 grey levels, cut into pieces at blank columns. Before it writes, apply draws the
languages' own names and compares them with the table, so another font, shaper or Pillow that draws otherwise is refused.
Drawing needs Pillow with raqm (`python -c "from PIL import features; print(features.check('raqm'))"`).
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
UI = ROOT / 'source/xdj-xz-toolkit/mods/ui'
TABLE = UI / 'l10n_data.h'
LOCK = UI / 'fonts/l10n-fonts.lock.json'
TEXTS = ROOT / 'localization/player-texts.json'
LOCALES = ('es', 'fr', 'de', 'pt', 'it', 'ja', 'ko', 'zh-Hans', 'zh-Hant', 'nl', 'pl', 'tr', 'uk', 'ar')  # l10n.inc's order
OWN_NAMES = {'es': 'Español', 'fr': 'Français', 'de': 'Deutsch', 'pt': 'Português', 'it': 'Italiano', 'ja': '日本語', 'ko': '한국어',
             'zh-Hans': '简体中文', 'zh-Hant': '繁體中文', 'nl': 'Nederlands', 'pl': 'Polski', 'tr': 'Türkçe', 'uk': 'Українська', 'ar': 'العربية'}
SIZES = (12, 20)      # the two scales: the most a line's ink may be high, and the largest font size tried
WORD_GAP = 3          # l10n.inc wraps where pieces stand this far apart
ALPHA, COMPONENTS, RUNS, ENGLISH, RECORDS = 'xz_l10n_alpha', 'xz_l10n_components', 'xz_l10n_runs', 'xz_l10n_english', 'xz_l10n_records'


class Table:
    """l10n_data.h as lists. A mask is [first run, runs, width, height, right to left]."""

    def __init__(self, path):
        text = Path(path).read_text(encoding='ascii')
        self.head = text[:text.index('static const')]
        body = {name: text[text.index(name + '[]={') + len(name) + 4:].split('\n};', 1)[0] if name != ENGLISH else
                text[text.index(name + '[]={') + len(name) + 4:].split('};', 1)[0] for name in (ALPHA, COMPONENTS, RUNS, ENGLISH, RECORDS)}
        numbers = lambda name: [int(n) for n in re.findall(r'\d+', body[name])]
        group = lambda flat, n: [flat[i:i + n] for i in range(0, len(flat), n)]
        self.alpha_rows = [len(re.findall(r'\d+', line)) for line in body[ALPHA].strip('\n').split('\n')]  # bytes on each line
        self.alpha = bytearray(numbers(ALPHA))
        self.components = [tuple(c) for c in group(numbers(COMPONENTS), 5)]
        self.runs = [tuple(r) for r in group(numbers(RUNS), 3)]
        english = bytes(numbers(ENGLISH))
        records = [(r[0], [r[1:6], r[6:11]]) for r in group(numbers(RECORDS), 11)]
        self.count = len(records) // len(LOCALES)
        self.keys = [english[o:english.index(0, o)].decode('ascii') for o, _ in records[:self.count]]
        for at, (offset, _) in enumerate(records):
            assert english[offset:english.index(0, offset)].decode('ascii') == self.keys[at % self.count], 'the locales list other messages'
        self.masks = [m for _, m in records]
        self.free, self.holes = [], []  # what release() gave back: component numbers, and [offset, bytes] of pixels

    def mask(self, locale, message, scale): return self.masks[LOCALES.index(locale) * self.count + message][scale]

    def pieces(self, mask):
        return [(x, y, self.components[c][2], self.components[c][3], self.pixels(c)) for c, x, y in self.runs[mask[0]:mask[0] + mask[1]]]

    def pixels(self, component):
        offset, length, width, height, codec = self.components[component]
        data = self.alpha[offset:offset + length]
        if codec == 0: out = [n for b in data for n in (b >> 4, b & 15)][:width * height]
        elif codec == 1: out = [a for i in range(0, length, 2) for a in [data[i + 1]] * data[i]]
        else: out = [b & 15 for b in data for _ in range((b >> 4) + 1)]
        assert len(out) == width * height
        return bytes(out)

    def replace(self, at, scale, drawn):
        """Record `at`, released before, gets the drawn (width, height, right to left, pieces). Its runs go where its old ones were."""
        width, height, rtl, pieces = drawn
        first, length = self.masks[at][scale][:2]
        if length: first = len(self.runs)  # not released: another record uses its runs
        sizes, index = {(w, h) for _, _, w, h, _ in pieces}, {}
        for i, (_, _, w, h, _) in enumerate(self.components):
            if (w, h) in sizes and i not in self.free: index.setdefault((w, h, self.pixels(i)), i)
        new = []
        for x, y, w, h, px in pieces:
            if (w, h, px) not in index:
                codec, data = pack(px)
                index[w, h, px] = self.add((len(data), w, h, codec), data)
            new.append((index[w, h, px], x, y))
        self.runs[first:first] = new
        for two in self.masks:
            for m in two:
                if m[0] >= first and m is not self.masks[at][scale]: m[0] += len(new)
        self.masks[at][scale][:] = [first, len(new), width, height, rtl]

    def release(self, at, scale):
        """Record `at` lets go of its line: pieces and pixels no other line uses are free for add()."""
        first, length = self.masks[at][scale][:2]
        if any((i, s) != (at, scale) and m[0] < first + length and first < m[0] + m[1] for i, two in enumerate(self.masks) for s, m in enumerate(two)): return
        kept = {c for c, _, _ in self.runs[:first]} | {c for c, _, _ in self.runs[first + length:]}
        gone = {c for c, _, _ in self.runs[first:first + length]} - kept
        for c in sorted(gone):
            offset, n = self.components[c][:2]
            if not any(o < offset + n and offset < o + k for i, (o, k, *_) in enumerate(self.components) if i not in gone): self.holes.append([offset, n])
        self.free += sorted(gone)
        self.runs[first:first + length] = []
        for two in self.masks:
            for m in two:
                if m[0] >= first + length: m[0] -= length
        self.masks[at][scale][:2] = [first, 0]

    def add(self, shape, data):
        """A new piece, in the place of released ones where there is room: the offsets are 21 bits, and the table is near that."""
        hole = min((h for h in self.holes if h[1] >= len(data)), key=lambda h: h[1], default=None)
        if hole:
            offset = hole[0]; self.alpha[offset:offset + len(data)] = data
            hole[0] += len(data); hole[1] -= len(data)
        else:
            offset = len(self.alpha); self.alpha += data; self.alpha_rows.append(len(data))
        if not self.free: self.free.append(len(self.components)); self.components.append(None)
        at = self.free.pop(0)
        self.components[at] = (offset, *shape)
        return at

    def write(self, path):
        block = b''.join(k.encode('ascii') + b'\0' for k in self.keys)
        starts, at = [], 0
        for key in self.keys: starts.append(at); at += len(key) + 1
        # The bit fields of l10n.inc
        assert all(o < 1 << 21 and n < 1 << 11 and w < 1 << 16 and h <= 32 for o, n, w, h, _ in self.components), 'a piece is too large for the table'
        assert len(self.components) < 1 << 15 and all(x < 1 << 12 and y < 1 << 5 for _, x, y in self.runs), 'too many pieces, or a line too wide'
        assert all(m[0] < 1 << 22 and m[1] < 1 << 10 and m[2] <= 4096 for two in self.masks for m in two), 'too many runs'
        alpha, i = [], 0
        for n in self.alpha_rows: alpha.append(','.join(map(str, self.alpha[i:i + n])) + ','); i += n
        row = lambda values: '{' + ','.join(map(str, values)) + '},'
        rows_of = lambda lines: [*lines[:-1], lines[-1].rstrip(',')]
        records = ['{%d,{%s,%s}},' % (starts[i % self.count] + i // self.count * len(block), row(two[0])[:-1], row(two[1])[:-1]) for i, two in enumerate(self.masks)]
        out = [self.head + f'static const unsigned char {ALPHA}[]={{', *rows_of(alpha), '};', f'static const struct xz_l10n_component {COMPONENTS}[]={{',
               *rows_of([row(c) for c in self.components]), '};', f'static const struct xz_l10n_run {RUNS}[]={{', *rows_of([row(r) for r in self.runs]), '};',
               f'static const char {ENGLISH}[]={{' + ','.join(map(str, block * len(LOCALES))) + '};',
               f'static const struct xz_l10n_record {RECORDS}[]={{', *rows_of(records), '};', '']
        Path(path).write_bytes('\n'.join(out).encode('ascii'))


def pack(px):
    """The shortest of l10n.inc's three codecs: two pixels a byte, (count, grey) pairs, (count - 1, grey) nibbles."""
    raw = bytes((px[i] << 4) | (px[i + 1] if i + 1 < len(px) else 0) for i in range(0, len(px), 2))
    pairs, nibbles, i = bytearray(), bytearray(), 0
    while i < len(px):
        j = i
        while j < len(px) and px[j] == px[i]: j += 1
        for n in range(i, j, 255): pairs += bytes((min(255, j - n), px[i]))
        for n in range(i, j, 16): nibbles.append((min(16, j - n) - 1) << 4 | px[i])
        i = j
    return min(((0, raw), (1, bytes(pairs)), (2, bytes(nibbles))), key=lambda c: len(c[1]))


def draw(text, locale, scale, fonts):
    """(width, height, right to left, [(x, y, w, h, greys 0..15)])"""
    from PIL import Image, ImageDraw, ImageFont
    name = locale if locale in ('ar', 'ja', 'ko', 'zh-Hans', 'zh-Hant') else 'latin'
    way = {'direction': 'rtl', 'language': 'ar'} if locale == 'ar' else {}
    for size in range(SIZES[scale], 4, -1):
        font = ImageFont.truetype(str(Path(fonts) / f'{name}.ttf'), size, layout_engine=ImageFont.Layout.RAQM)
        font.set_variation_by_axes([400 if a['name'] in (b'Weight', 'Weight') else a['default'] for a in font.get_variation_axes()])
        x0, y0, x1, y1 = font.getbbox(text, anchor='ls', **way)
        if y1 - y0 <= SIZES[scale]: break
    image = Image.new('L', (x1 - x0, y1 - y0))
    ImageDraw.Draw(image).text((-x0, -y0), text, font=font, fill=255, anchor='ls', **way)
    pieces, x, (width, height) = [], 0, image.size
    ink = [image.crop((i, 0, i + 1, height)).getbbox() is not None for i in range(width)]
    while x < width:
        if not ink[x]: x += 1; continue
        a = x
        while x < width and ink[x]: x += 1
        left, top, right, bottom = image.crop((a, 0, x, height)).getbbox()
        part = image.crop((a + left, top, a + right, bottom))
        pieces.append((a + left, top, part.width, part.height, bytes((v + 8) // 17 for v in part.tobytes())))
    return width, height, int(locale == 'ar'), pieces


def rows(mask, pieces, width):
    """How many lines l10n.inc's xz_l10n_wrap needs, and the widest of them."""
    out, items = [], [(p[0], p[0] + p[2]) for p in pieces]
    if mask[4]: items = [(-b, -a) for a, b in reversed(items)]
    begin = 0
    while begin < len(items):
        b = begin + 1
        while b < len(items) and items[b][1] - items[begin][0] <= width: b += 1
        if b < len(items):
            cut = b
            while cut > begin + 1 and items[cut][0] - items[cut - 1][1] < WORD_GAP: cut -= 1
            if cut > begin + 1: b = cut
        out.append(items[b - 1][1] - items[begin][0]); begin = b
    return len(out), max(out)


def verify_drawing(table, fonts):
    """This machine draws what is in the table: every language's own name, both sizes."""
    from PIL import features
    if not features.check('raqm'): raise SystemExit('Pillow has no raqm here, which the shaping needs')
    for name, entry in json.loads(LOCK.read_text())['files'].items():
        if name.endswith('.ttf') and hashlib.sha256((Path(fonts) / name).read_bytes()).hexdigest() != entry['sha256']: raise SystemExit(f'{name} is not the pinned font')
    for locale, own in OWN_NAMES.items():
        for scale in (0, 1):
            mask = table.mask(locale, table.keys.index('LANGUAGE ' + locale), scale)
            if draw(own, locale, scale, fonts) != (mask[2], mask[3], mask[4], table.pieces(mask)):
                raise SystemExit(f'{own} drawn here is not what the table holds (size {SIZES[scale]}): another Pillow, FreeType or shaper?')


def problems(table, texts, fonts=None):
    out = []
    sources = '\n'.join(p.read_text(encoding='utf-8', errors='replace') for p in sorted(UI.glob('*.[ch]')) if p != TABLE)
    for message in texts['messages']:
        english = message['english']
        if set(message['translations']) != set(LOCALES): out.append(f'{english[:50]}...: a language is missing or unknown')
        if 'xz_l10n_authored("' + english.replace('"', '\\"') + '")' not in sources: out.append(f'{english[:50]}...: no C file shows this string')
        if message.get('replaces') in table.keys: out.append(f'{english[:50]}...: the string it replaces is still in the table')
        if english not in table.keys: out.append(f'{english[:50]}...: not in the table (run apply)'); continue
        for locale, text in message['translations'].items():
            box = message['box']
            for scale in (0, 1):
                mask = table.mask(locale, table.keys.index(english), scale)
                if scale == 0:
                    lines, _ = rows(mask, table.pieces(mask), box['width'])
                    if lines > box['lines']: out.append(f'{locale}: {lines} lines, the box holds {box["lines"]}: {text[:50]}...')
                if fonts and draw(text, locale, scale, fonts) != (mask[2], mask[3], mask[4], table.pieces(mask)):
                    out.append(f'{locale}: the table does not hold the pixels of: {text[:50]}...')
    return out


def apply(table, texts, fonts):
    before = {(l, k, s): (m[2:], table.pieces(m)) for l in LOCALES for i, k in enumerate(table.keys) for s in (0, 1) for m in [table.mask(l, i, s)]}
    for message in texts['messages']:
        old = message['english'] if message['english'] in table.keys else message['replaces']
        at = table.keys.index(old)
        table.keys[at] = message['english']
        new = {}
        for l, locale in enumerate(LOCALES):
            for scale in (0, 1):
                shape, pieces = before.pop((locale, old, scale))
                line = draw(message['translations'][locale], locale, scale, fonts)
                if (*shape, pieces) != line: new[l * table.count + at, scale] = line
        for place in new: table.release(*place)
        for place, line in new.items(): table.replace(*place, line)
        print(f'{message["english"][:60]}... {len(new)} of {2 * len(LOCALES)} lines drawn')
    for (locale, key, scale), (shape, pieces) in before.items():
        mask = table.mask(locale, table.keys.index(key), scale)
        assert (mask[2:], table.pieces(mask)) == (shape, pieces), f'{locale} {key!r} would change'
    print(f'{len(before) // 2} other texts keep their pixels')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('command', choices=('fonts', 'check', 'apply'))
    p.add_argument('--fonts', type=Path)
    a = p.parse_args()
    if a.command != 'check' and not a.fonts: p.error('--fonts is needed')
    if a.command == 'fonts':
        a.fonts.mkdir(parents=True, exist_ok=True)
        for name, entry in json.loads(LOCK.read_text())['files'].items():
            data = urllib.request.urlopen(entry['url'], timeout=120).read()
            if hashlib.sha256(data).hexdigest() != entry['sha256']: raise SystemExit(f'{name}: not the pinned file')
            (a.fonts / name).write_bytes(data)
        return 0
    table, texts = Table(TABLE), json.loads(TEXTS.read_text(encoding='utf-8'))
    if a.fonts: verify_drawing(table, a.fonts)
    if a.command == 'apply':
        apply(table, texts, a.fonts)
        table.write(TABLE)
        table = Table(TABLE)
    found = problems(table, texts, a.fonts)
    for line in found: print('BAD ' + line)
    print(f'player texts: {len(found)} problem(s)' if found else 'player texts: current')
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
