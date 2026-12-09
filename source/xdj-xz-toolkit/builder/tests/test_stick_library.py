# SPDX-License-Identifier: MIT
"""Both rekordbox libraries on one USB in the desktop app: stem browsing, batch selection, the single-track
locate and the OverCue index list a Device Library Plus track the export does not, once."""
from pathlib import Path
import shutil
import tempfile
import unittest

from builder import onelibrary, overcue_writer as writer, rekordbox_pdb, stem_library, stick_library
from builder.tests.pdb_fixture import write_export
from builder.tests.test_overcue_writer import QuietJob

SAMPLE = Path(__file__).parent / "fixtures" / "onelibrary" / "rekordbox7-sample" / "exportLibrary.db"
PLUS_PATHS = {1: "/Contents/Kevin MacLeod/Incompetech/electrodoodle.mp3",
              2: "/Contents/Kevin MacLeod/Electronic Light/cipher.mp3",
              3: "/Contents/Kevin MacLeod/Funkorama/coldfunk.mp3"}


class StickLibraryTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        folder = self.root.joinpath(*onelibrary.EXPORT_LIBRARY).parent
        folder.mkdir(parents=True)
        shutil.copyfile(SAMPLE, folder / "exportLibrary.db")
        for path in list(PLUS_PATHS.values()) + ["/Contents/Other/Only in export.wav"]:
            target = self.root / path.lstrip("/")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b"audio fixture")

    def tearDown(self):
        self.temp.cleanup()

    def export(self, mapping):
        write_export(self.root.joinpath(*rekordbox_pdb.EXPORT_PDB), mapping)

    def test_different_tracks_listed_once_each(self):
        # The export lists one Plus file (in other letter case) and one of its own.
        self.export({7: PLUS_PATHS[1].upper().replace("/CONTENTS", "/Contents"), 8: "/Contents/Other/Only in export.wav"})
        tracks = stick_library.tracks(self.root)
        by_id = {t["id"]: t for t in tracks}
        self.assertEqual(sorted(by_id), [7, 8, stick_library.PLUS_BASE + 2, stick_library.PLUS_BASE + 3])
        self.assertEqual(by_id[stick_library.PLUS_BASE + 3]["file_path"], PLUS_PATHS[3])
        self.assertEqual(by_id[stick_library.PLUS_BASE + 3]["library"], "device_library_plus")
        self.assertEqual(by_id[7]["library"], "device_library")
        result = stem_library.browse({"volume": str(self.root)}, QuietJob())
        self.assertEqual(result["total"], 4)
        self.assertEqual(stick_library.find_track(self.root, PLUS_PATHS[3]), (stick_library.PLUS_BASE + 3, PLUS_PATHS[3]))
        self.assertEqual(stick_library.find_track(self.root, "/Contents/Other/Only in export.wav")[0], 8)

    def test_plus_only_stick(self):
        self.assertTrue(stick_library.has_library(self.root))
        self.assertEqual(sorted(t["id"] - stick_library.PLUS_BASE for t in stick_library.tracks(self.root)), [1, 2, 3])
        self.assertEqual(stem_library.browse({"volume": str(self.root)}, QuietJob())["total"], 3)

    def test_unreadable_plus_leaves_the_export(self):
        self.export({8: "/Contents/Other/Only in export.wav"})
        db = self.root.joinpath(*onelibrary.EXPORT_LIBRARY)
        db.write_bytes(db.read_bytes()[:-100])
        self.assertEqual([t["id"] for t in stick_library.tracks(self.root)], [8])

    def test_overcue_index_keys_plus_tracks_by_content_id(self):
        self.assertEqual(writer.index_slot(5), ("tracks", "5"))
        self.assertEqual(writer.index_slot(stick_library.PLUS_BASE + 3), ("tracks_onelibrary", "3"))
        entry = {"bundle": "b" * 16, "file_path": PLUS_PATHS[3]}
        merged, replaced = writer.merge({"schema": writer.INDEX_SCHEMA, "tracks": {}}, stick_library.PLUS_BASE + 3, entry,
                                        lambda bundle: True)
        self.assertEqual(merged["tracks_onelibrary"]["3"], entry)
        self.assertEqual(merged["tracks"], {})
        self.assertFalse(replaced)
        # A later export of the same file under an export.pdb id replaces the Plus entry: one entry per file.
        merged, replaced = writer.merge(merged, 9, entry, lambda bundle: True)
        self.assertEqual((merged["tracks"]["9"], merged["tracks_onelibrary"]), (entry, {}))

    def test_live_stems_finds_a_plus_track_from_the_file_bytes(self):
        self.assertEqual(onelibrary.track_path(SAMPLE.read_bytes(), b"", 2), PLUS_PATHS[2])
        self.assertIsNone(onelibrary.track_path(SAMPLE.read_bytes(), b"", 99))


if __name__ == "__main__":
    unittest.main()
