# SPDX-License-Identifier: MIT
"""Four-stem publication safety, with the native audio verifier at its I/O boundary."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from builder import raw4_writer as writer
from builder.tests.test_overcue_writer import QuietJob
from builder.jobs import Cancelled


def render_fixture(root):
    rendered = root / 'rendered'
    rendered.mkdir()
    stems = {}
    for number, stem in enumerate(writer.STEMS):
        payload = bytes([number + 1]) * 32
        (rendered / writer.stem_file(stem)).write_bytes(payload)
        digest = hashlib.sha256(payload).hexdigest()
        stems[stem] = {'sha256': digest, 'page_table_sha256': digest}
    (rendered / 'result.json').write_text(json.dumps({
        'format': 'xz-raw4-render/1', 'frames': 8, 'sample_rate': 44100,
        'sums_to_source': True, 'stems': stems}))
    return rendered


class SharedBundleTests(unittest.TestCase):
    def test_another_source_with_the_same_stems_keeps_the_published_bundle(self):
        # Retagging a track, or wrapping the same PCM in WAV and FLAC, changes the source's
        # hash without changing the content-addressed bundle. No audio has to be copied again.
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            rendered = render_fixture(root)

            def verified(path, pcm, frames, rate):
                self.assertEqual((frames, rate), (8, 44100))
                digest = hashlib.sha256(path.read_bytes()).hexdigest()
                self.assertEqual(digest, pcm)
                return digest

            def publish(track_id, digest):
                return writer.publish(root, f'/Contents/{track_id}.wav', track_id, digest,
                                      'wav', rendered, 'test', 'test', QuietJob(), source={'size': 1234})

            with mock.patch.object(writer.writer, 'verify_role', side_effect=verified):
                first = publish(1, 'a' * 64)
                folder = root / writer.FOLDER / first['bundle']
                before = {path.name: path.read_bytes() for path in folder.iterdir()}
                with mock.patch.object(writer.shutil, 'disk_usage', return_value=mock.Mock(free=0)), \
                     mock.patch.object(writer.writer, 'copy_with_progress', side_effect=AssertionError('Copied shared audio')):
                    second = publish(2, 'b' * 64)
                self.assertEqual(second['bundle'], first['bundle'])
                self.assertEqual({path.name: path.read_bytes() for path in folder.iterdir()}, before)
                index = writer.read_index(root / writer.FOLDER)[0]
                self.assertEqual(index['tracks']['1']['source_sha256'], 'a' * 64)
                self.assertEqual(index['tracks']['2']['source_sha256'], 'b' * 64)
                self.assertEqual(index['tracks']['1']['bundle'], index['tracks']['2']['bundle'])


    def test_a_failed_repair_keeps_audio_that_the_player_can_still_read(self):
        # RAW4's manifest is provenance only; the player opens the index and audio.
        # A missing manifest must not turn an unsuccessful repair into audio loss.
        for failure in ('space', 'cancel'):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary).resolve()
                rendered = render_fixture(root)
                result, _ = writer._rendered(rendered)
                pcm = {stem: result['stems'][stem]['sha256'] for stem in writer.STEMS}
                folder = root / writer.FOLDER / writer.bundle_name(pcm, pcm)
                folder.mkdir(parents=True)
                before = {}
                for stem in writer.STEMS:
                    name = writer.stem_file(stem)
                    before[name] = (rendered / name).read_bytes()
                    (folder / name).write_bytes(before[name])
                disk = mock.Mock(free=0 if failure == 'space' else 1 << 30)
                with mock.patch.object(writer.writer, 'verify_role', side_effect=lambda path, digest, frames, rate: digest), \
                     mock.patch.object(writer.shutil, 'disk_usage', return_value=disk), \
                     mock.patch.object(writer.writer, 'copy_with_progress', side_effect=Cancelled('Cancelled')):
                    with self.assertRaises(ValueError if failure == 'space' else Cancelled):
                        writer.publish(root, '/Contents/one.wav', 1, 'a' * 64, 'wav', rendered, 'test', 'test',
                                       QuietJob(), source={'size': 1234})
                self.assertTrue(folder.is_dir(), 'A failed repair deleted the existing audio')
                self.assertEqual({path.name: path.read_bytes() for path in folder.iterdir()}, before)
                with mock.patch.object(writer.writer, 'verify_role', side_effect=lambda path, digest, frames, rate: digest):
                    writer.publish(root, '/Contents/one.wav', 1, 'a' * 64, 'wav', rendered, 'test', 'test',
                                   QuietJob(), source={'size': 1234})
                self.assertTrue((folder / writer.MANIFEST).is_file())


if __name__ == '__main__':
    unittest.main()
