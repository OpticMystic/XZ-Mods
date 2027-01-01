# SPDX-License-Identifier: MIT
"""Reuse checks only the four bounded page tables and file geometry, never FLAC payloads."""
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock

from builder import raw4, raw4_writer as writer


class CurrentSetTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.source = self.root / 'Contents/one.wav'
        self.source.parent.mkdir(); self.source.write_bytes(b'the original source')
        self.folder = self.root / writer.FOLDER / '0123456789abcdef'
        self.folder.mkdir(parents=True)
        (self.folder / writer.MANIFEST).write_text('{}')
        frames = 32768 + 17
        self.entry = {'bundle': self.folder.name, 'file_path': '/Contents/one.wav', 'frames': frames, 'stems': 4,
                      'sample_rate': 44100, 'page_bytes': 131072, 'page_codec': 'flac-44k1',
                      'source_size': self.source.stat().st_size,
                      'source_sha256': hashlib.sha256(self.source.read_bytes()).hexdigest()}
        for number, stem in enumerate(writer.STEMS):
            # Payload is deliberately not FLAC: this check must not try to decode it.
            header = b'OVPGZ004' + struct.pack('>IIQ', 131072, 2, frames * 4)
            table = (struct.pack('>QII', 120, 512, 131072) + bytes([number]) * 32 +
                     struct.pack('>QII', 632, 20, 68) + bytes([number + 1]) * 32)
            self.file(stem).write_bytes(header + table + bytes(532))
            self.entry[writer.INDEX_KEYS[stem] + '_page_table_sha256'] = hashlib.sha256(header + table).hexdigest()
            self.entry[writer.INDEX_KEYS[stem] + '_sha256'] = 'a' * 64
        self.index()

    def file(self, stem):
        return self.folder / writer.stem_file(stem)

    def index(self):
        (self.root / writer.FOLDER / 'index.json').write_text(json.dumps({
            'schema': writer.INDEX_SCHEMA, 'tracks': {'1': self.entry}, 'tracks_onelibrary': {}}))

    def current(self):
        return raw4.is_current(self.root, self.entry['file_path'], self.source)

    def test_reuse_reads_tables_only(self):
        original = Path.open
        reads = []

        class Watched:
            def __init__(self, file): self.file = file
            def __getattr__(self, name): return getattr(self.file, name)
            def __enter__(self): return self
            def __exit__(self, *args): return self.file.__exit__(*args)
            def read(self, size=-1):
                data = self.file.read(size); reads.append(len(data)); return data

        def opened(path, *args, **kwargs):
            file = original(path, *args, **kwargs)
            return Watched(file) if path.suffix == '.pgz' else file
        with mock.patch.object(Path, 'open', opened), \
             mock.patch.object(writer.writer, 'verify_role', side_effect=AssertionError('Full decode during reuse')):
            self.assertTrue(self.current())
        self.assertEqual(sum(reads), 4 * (24 + 2 * 48))

    def test_every_stem_is_required(self):
        for stem in writer.STEMS:
            with self.subTest(stem=stem):
                path = self.file(stem); old = path.read_bytes(); path.unlink()
                try: self.assertFalse(self.current())
                finally: path.write_bytes(old)

    def test_truncated_appended_and_wrong_table_files_are_not_current(self):
        path = self.file('bass'); old = path.read_bytes()
        for damaged in (old[:-1], old + b'x', old[:60], b'OVPGZ003' + old[8:], old[:100] + b'x' + old[101:]):
            with self.subTest(size=len(damaged)):
                path.write_bytes(damaged)
                try: self.assertFalse(self.current())
                finally: path.write_bytes(old)

    def test_indexed_size_rate_and_table_identity_are_checked(self):
        for key, value in (('frames', self.entry['frames'] + 1), ('frames', True), ('page_bytes', 4),
                           ('sample_rate', 96000), ('bass_sha256', 'broken'), ('bass_page_table_sha256', 'b' * 64)):
            with self.subTest(key=key, value=value):
                old = self.entry[key]; self.entry[key] = value; self.index()
                try: self.assertFalse(self.current())
                finally: self.entry[key] = old; self.index()

    def test_even_a_resigned_table_must_describe_the_complete_file(self):
        path = self.file('bass'); old = path.read_bytes(); key = 'bass_page_table_sha256'; digest = self.entry[key]
        for offset, fmt, value in ((12, '>I', 4097), (24, '>Q', 2**64 - 1), (32, '>I', 0),
                                   (36, '>I', 68), (72, '>Q', 633), (84, '>I', 64)):
            with self.subTest(offset=offset, value=value):
                damaged = bytearray(old); struct.pack_into(fmt, damaged, offset, value)
                path.write_bytes(damaged); self.entry[key] = hashlib.sha256(damaged[:120]).hexdigest(); self.index()
                try: self.assertFalse(self.current())
                finally: path.write_bytes(old); self.entry[key] = digest; self.index()


if __name__ == '__main__':
    unittest.main()
