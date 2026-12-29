import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xz_player_l10n as l10n


class PlayerTableTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.table = l10n.Table(l10n.TABLE)
        cls.texts = json.loads(l10n.TEXTS.read_text(encoding='utf-8'))

    def test_reads_and_writes_the_table_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.table.write(Path(tmp) / 'copy.h')
            self.assertEqual((Path(tmp) / 'copy.h').read_bytes(), l10n.TABLE.read_bytes())

    def test_texts_are_in_the_table_and_fit(self):
        self.assertEqual(l10n.problems(self.table, self.texts), [])

    def test_packing_round_trips_through_every_codec(self):
        table = copy.copy(self.table)
        for px in (bytes([1, 15, 3]), bytes([7] * 40), bytes([0] * 300), bytes(range(16)) * 3):
            codec, data = l10n.pack(px)
            table.alpha, table.components = bytearray(data), [(0, len(data), len(px), 1, codec)]
            self.assertEqual(table.pixels(0), px)

    def test_a_replaced_line_leaves_every_other_one(self):
        table = l10n.Table(l10n.TABLE)
        at, other = table.count * 3 + 5, [(i, s) for i in (0, table.count * 3 + 4, table.count * 3 + 6, len(table.masks) - 1) for s in (0, 1)]
        before = [table.pieces(table.masks[i][s]) for i, s in other]
        drawn = (9, 4, 0, [(0, 1, 3, 2, bytes([1, 2, 3, 4, 5, 6])), (6, 0, 3, 4, bytes([9] * 12))])
        table.release(at, 0)
        table.replace(at, 0, drawn)
        with tempfile.TemporaryDirectory() as tmp:
            table.write(Path(tmp) / 'new.h')
            again = l10n.Table(Path(tmp) / 'new.h')
        self.assertEqual(again.pieces(again.masks[at][0]), drawn[3])
        self.assertEqual([again.pieces(again.masks[i][s]) for i, s in other], before)


if __name__ == '__main__':
    unittest.main()
