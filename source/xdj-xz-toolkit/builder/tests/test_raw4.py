# SPDX-License-Identifier: MIT
"""Raw four-stem sets: the split, the published set, playlists and the command, without a separation model.

The tests on real files need numpy, soundfile, FFmpeg and the two native helpers (XZ_AUDIO_HELPER, XZ_OVERCUE_CHECK)."""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

from builder import cache, engines, onelibrary, overcue_writer, raw4, raw4_writer, rekordbox_pdb
from builder.jobs import Cancelled
from builder.tests.pdb_fixture import write_export
from builder.tests.test_overcue_writer import QuietJob

try:
    import numpy as np
    import soundfile as sf
    from builder import raw4_render
except ImportError as exc:
    np, AUDIO_MISSING = None, f'numpy and soundfile are needed ({exc})'
else:
    AUDIO_MISSING = ''

BUILDER = Path(__file__).resolve().parents[1]
HELPER, CHECKER = os.environ.get('XZ_AUDIO_HELPER'), os.environ.get('XZ_OVERCUE_CHECK')
RATE = 44100


class ProcessJob(QuietJob):
    """Runs the numpy scripts with this interpreter; -I is dropped so its packages stay visible."""

    def run(self, argv, *, cwd=None, env=None):
        result = subprocess.run([str(arg) for arg in argv if arg != '-I'], cwd=cwd, env=env, capture_output=True, text=True,
                                encoding='utf-8', errors='replace')
        if result.returncode:
            raise RuntimeError(f'Process failed ({result.returncode}): {result.stdout}{result.stderr}')
        return result.stdout


def music(seconds, seed=1):
    """A kick, a bass, a chord and a voice-like tone: 16-bit parts, true stereo."""
    rng, t = np.random.default_rng(seed), np.arange(int(seconds * RATE)) / RATE
    kick = np.sin(2 * np.pi * 55 * t) * np.exp(-((t * 2) % 1) * 9) * 0.5
    bass = 0.25 * np.sign(np.sin(2 * np.pi * 82 * t)) * ((t * 4) % 1 < 0.5)
    chord = 0.08 * sum(np.sin(2 * np.pi * f * t) for f in (220, 277, 330))
    voice = 0.2 * np.sin(2 * np.pi * (440 + 30 * np.sin(2 * np.pi * 5 * t)) * t) * (np.sin(2 * np.pi * 0.3 * t) > 0)
    parts = {name: np.stack([part * 0.9, part], 1) + rng.normal(0, 0.002, (len(t), 2))
             for name, part in (('drums', kick), ('bass', bass), ('other', chord), ('vocals', voice))}
    return {name: np.rint(part * 32767).astype(np.int32) for name, part in parts.items()}


@unittest.skipIf(AUDIO_MISSING, AUDIO_MISSING)
class SplitTests(unittest.TestCase):
    def check(self, mix, estimates):
        stems = raw4_render.split(mix, estimates)
        self.assertEqual(set(stems), set(raw4_render.STEMS))
        self.assertTrue(all(part.dtype == np.dtype('<i2') for part in stems.values()))
        np.testing.assert_array_equal(sum(part.astype(np.int64) for part in stems.values()), mix)
        return stems

    def test_the_four_stems_add_up_to_the_mix(self):
        rng = np.random.default_rng(3)
        mix = rng.integers(-32768, 32768, (50000, 2)).astype(np.int16)
        self.check(mix, {name: mix * share + rng.normal(0, 900, mix.shape) for name, share in (('vocal', .3), ('drums', .4), ('bass', .2))})

    def test_an_estimate_is_only_rounded_while_the_rest_fits(self):
        mix = np.array([[1000, -1000], [5, 6]], np.int16)
        estimates = {'vocal': np.array([[100.4, -3], [0, 0]]), 'drums': np.array([[7, 7], [1, 1]]), 'bass': np.array([[-9, 2], [0, 5]])}
        stems = self.check(mix, estimates)
        np.testing.assert_array_equal(stems['vocal'], [[100, -3], [0, 0]])
        np.testing.assert_array_equal(stems['drums'], [[7, 7], [1, 1]])

    def test_estimates_far_louder_than_the_mix_still_add_up(self):
        rng = np.random.default_rng(4)
        mix = rng.choice(np.array([-32768, -1, 0, 1, 32767], np.int16), (20000, 2))
        self.check(mix, {name: rng.choice([-90000.0, -32768.0, 0.0, 32767.0, 90000.0], mix.shape) for name in ('vocal', 'drums', 'bass')})

    def test_level_zero_pages_decode_to_the_same_audio(self):
        page = (music(1)['drums'] + music(1)['other'])[:32768].astype('<i2').tobytes()
        flac = raw4_render.overcue_flac_pack
        zero, usual = (flac._encode_page(memoryview(page), RATE, True, level)[0] for level in (0, None))
        self.assertNotEqual(zero, usual)
        self.assertGreaterEqual(len(zero), len(usual))
        self.assertEqual(sf.read(io.BytesIO(zero), dtype='int16')[0].astype('<i2').tobytes(), page)


class LibraryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.tracks = {n: f'/Contents/A/t{n}.wav' for n in range(1, 6)}
        write_export(self.root.joinpath(*rekordbox_pdb.EXPORT_PDB), self.tracks, playlists=[
            (1, 0, 'Clubs', True, []), (2, 1, 'Friday', False, [4, 2, 4, 1]), (3, 0, 'Friday', False, [5]), (4, 0, 'Warm up', False, [])])

    def test_playlists_have_their_folder_and_their_order(self):
        found = {item['path']: item['track_ids'] for item in raw4.playlists(self.root)}
        self.assertEqual(found, {'Clubs/Friday': [4, 2, 4, 1], 'Friday': [5], 'Warm up': []})

    def test_a_playlist_is_chosen_by_path_or_an_unambiguous_name(self):
        self.assertEqual(raw4.choose_playlist(self.root, 'clubs/friday')['track_ids'], [4, 2, 4, 1])
        self.assertEqual(raw4.choose_playlist(self.root, 'Friday')['track_ids'], [5])  # the full path of the root one
        with self.assertRaisesRegex(ValueError, 'no playlist "Nope"'):
            raw4.choose_playlist(self.root, 'Nope')

    def test_a_selection_keeps_playlist_order_and_drops_repeats(self):
        root, chosen = raw4._selection({'volume': str(self.root), 'playlist': 'Clubs/Friday'})
        self.assertEqual((root, [track for track, _ in chosen]), (cache._safe_path(self.root), [4, 2, 1]))
        with self.assertRaisesRegex(ValueError, 'Not in this USB library: 9'):
            raw4._selection({'volume': str(self.root), 'track_ids': [1, 9]})

    def test_device_library_plus_playlists(self):
        rows = {'playlist': [(1, 'Sets', 0, 1), (2, 'Late', 1, 0)], 'playlist_content': [(2, 7, 2), (2, 8, 1)]}
        import sqlite3

        @contextlib.contextmanager
        def library(_):
            db = sqlite3.connect(':memory:')
            db.row_factory = sqlite3.Row
            db.execute('CREATE TABLE playlist(playlist_id, name, playlist_id_parent, attribute)')
            db.execute('CREATE TABLE playlist_content(playlist_id, content_id, sequenceNo)')
            db.executemany('INSERT INTO playlist VALUES (?,?,?,?)', rows['playlist'])
            db.executemany('INSERT INTO playlist_content VALUES (?,?,?)', rows['playlist_content'])
            yield db
        with mock.patch.object(onelibrary, 'open_library', library):
            self.assertEqual(onelibrary.playlists(self.root), [{'id': 2, 'name': 'Late', 'path': 'Sets/Late', 'track_ids': [8, 7]}])


class ModelTests(unittest.TestCase):
    def test_four_stems_come_from_pinned_models_beside_the_unchanged_registry(self):
        registry, extra = engines.registry(), engines.four_stem_registry()
        self.assertEqual(set(extra['four_stem']), set(registry['presets']))
        self.assertNotIn('four_stem', registry)  # an installed engine is recognised by the registry's bytes
        separators, models = {**registry['separators'], **extra['separators']}, {**registry['models'], **extra['models']}
        for preset in extra['four_stem'].values():
            sources = [source for item in preset['passes'] for source in item['sources']]
            self.assertEqual(sorted(sources), ['bass', 'drums', 'vocals'])
            for item in preset['passes']:
                for name in separators[item['model']]['weights']:
                    self.assertRegex(models[name]['sha256'], '^[0-9a-f]{64}$')
                    self.assertTrue(models[name]['url'].startswith('https://'))
                    self.assertEqual(registry['licenses'][models[name]['license']]['spdx'], 'MIT')
        for name, record in extra['models'].items():  # the file's name carries the start of its hash
            self.assertTrue(record['sha256'].startswith(name.split('-')[1].split('.')[0]))

    @unittest.skipIf(np is None, AUDIO_MISSING)
    def test_the_worker_adds_bass_only_when_asked(self):
        spec = importlib.util.spec_from_file_location('xz_builder_inference_raw4', BUILDER / 'inference.py')
        inference = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(inference)
        for preset in ('balanced', 'fast', 'umxhq'):
            session = inference.Session.__new__(inference.Session)
            session.registry, session.preset_id = inference.manifest(), preset
            session.preset = session.registry['presets'][preset]
            before = [source for item in session.passes_for(['vocals', 'harmonics']) for source in item['sources']]
            self.assertNotIn('bass', before)
            four = [source for item in session.passes_for(['vocals', 'drums', 'bass']) for source in item['sources']]
            self.assertEqual(sorted(four), ['bass', 'drums', 'vocals'])
        mix = np.full((1000, 2), 0.5, np.float32)
        parts = inference.encode_parts(mix, {'vocals': mix * .2, 'drums': mix * .3, 'bass': mix * .1}, ('vocals', 'drums', 'bass', 'harmonics'))
        rest, gain = parts['harmonics']
        self.assertAlmostEqual(float(rest[0, 0]) / gain / 32767, 0.2, 4)


@unittest.skipIf(AUDIO_MISSING, AUDIO_MISSING)
@unittest.skipUnless(HELPER and CHECKER and shutil.which('ffmpeg'), 'Set XZ_AUDIO_HELPER and XZ_OVERCUE_CHECK, and install FFmpeg')
class PrepareTests(unittest.TestCase):
    FORMATS = {1: ('one.flac', []), 2: ('two.wav', []), 3: ('three.aiff', []), 4: ('four.mp3', ['-b:a', '320k']), 5: ('five.m4a', ['-c:a', 'aac', '-b:a', '256k'])}

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.usb, self.stems = self.root / 'usb', self.root / 'stems'
        self.resources = self.root / 'resources'
        (self.resources / 'inference').mkdir(parents=True)
        for name in raw4.SCRIPTS:
            shutil.copyfile(BUILDER / name, self.resources / 'inference' / name)
        shutil.copy2(CHECKER, self.resources / 'xz-overcue-check')
        shutil.copy2(HELPER, self.resources / 'xz-audio-helper')
        (self.root / 'data').mkdir()
        for patch in (mock.patch.dict(os.environ, {'XZ_BUILDER_RESOURCES': str(self.resources), 'XZ_BUILDER_DATA': str(self.root / 'data')}),
                      mock.patch('builder.stem_import.import_python', return_value=sys.executable)):
            patch.start()
            self.addCleanup(patch.stop)

    def track(self, number, seconds=9):
        name, codec = self.FORMATS[number]
        parts = music(seconds, number)
        mix = np.clip(sum(parts.values()), -32768, 32767).astype('<i2')
        path = self.usb / 'Contents/A' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 's16le', '-ar', str(RATE), '-ac', '2', '-i', 'pipe:0', *codec, str(path)],
                       input=mix.tobytes(), check=True)
        write_export(self.usb.joinpath(*rekordbox_pdb.EXPORT_PDB), {number: '/Contents/A/' + name}, playlists=[(1, 0, 'Set', False, [number])])
        decoded = self.root / 'decoded.wav'
        decoded.unlink(missing_ok=True)
        subprocess.run([HELPER, 'convert', str(path), str(decoded)], check=True, capture_output=True)
        full = np.frombuffer(decoded.read_bytes()[44:], '<i2').reshape(-1, 2)
        shutil.rmtree(self.stems, ignore_errors=True)
        self.stems.mkdir()
        for part in ('vocals', 'drums', 'bass'):  # as long as the decoded track, as a separator returns them
            padded = np.zeros((len(full), 2), np.int32)
            count = min(len(full), len(parts[part]))
            padded[:count] = parts[part][:count]
            sf.write(self.stems / f'{part}.wav', padded.astype(np.int16), RATE, subtype='PCM_16')
        return path, full

    def prepare(self, job=None, **extra):
        return raw4.prepare({'volume': str(self.usb), 'playlist': 'Set', 'stems': str(self.stems), **extra}, job or ProcessJob(), self.resources)

    def stored(self, entry, stem):
        data = (self.usb / 'XZ_STEMS' / entry['bundle'] / raw4_writer.stem_file(stem)).read_bytes()
        count, audio = int.from_bytes(data[12:16], 'big'), []
        for page in range(count):
            row = data[24 + 48 * page:72 + 48 * page]
            offset, size = int.from_bytes(row[:8], 'big'), int.from_bytes(row[8:12], 'big')
            audio.append(sf.read(io.BytesIO(data[offset:offset + size]), dtype='int16', always_2d=True)[0])
        return np.concatenate(audio)

    def test_every_format_gives_four_stems_that_add_up_to_what_the_decks_play(self):
        for number, (name, _) in self.FORMATS.items():
            with self.subTest(name):
                path, full = self.track(number)
                report = self.prepare()
                item = report['items'][0]
                self.assertEqual((report['prepared'], item['state'], item.get('error')), (1, 'prepared', None))
                self.assertTrue(item['waveforms'], item.get('waveform_error'))
                entry = raw4_writer.find(self.usb, '/Contents/A/' + name)
                self.assertEqual((entry['frames'], entry['source_size'], entry['sample_rate'], entry['stems']), (len(full), path.stat().st_size, RATE, 4))
                total = sum(self.stored(entry, stem).astype(np.int32) for stem in raw4_writer.STEMS)
                np.testing.assert_array_equal(total, full)
                checked = json.loads(subprocess.run([CHECKER, str(path)], capture_output=True, text=True, check=True).stdout)
                self.assertEqual((checked['format'], checked['verified_stems'], checked['source_identity_verified'], checked['frames']),
                                 ('xz-raw4-stems/1', 4, True, len(full)))

    def test_a_current_set_is_kept_a_changed_track_made_again_and_the_old_set_removed(self):
        path, _ = self.track(2)
        first = self.prepare()['items'][0]
        self.assertEqual(self.prepare()['reused'], 1)
        self.assertEqual(self.prepare(again=True)['items'][0]['bundle'], first['bundle'])
        self.track(1)  # another file, another library
        path2, _ = self.track(2, seconds=8)
        second = self.prepare()['items'][0]
        self.assertEqual(second['state'], 'prepared')
        self.assertEqual(second['removed_previous'], [first['bundle']])
        self.assertFalse((self.usb / 'XZ_STEMS' / first['bundle']).exists())
        self.assertEqual(len(raw4_writer.entries(raw4_writer.read_index(self.usb / 'XZ_STEMS')[0])), 1)

    def test_a_damaged_set_is_written_again(self):
        self.track(1)
        entry = self.prepare()['items'][0]
        file = self.usb / 'XZ_STEMS' / entry['bundle'] / raw4_writer.stem_file('bass')
        data = bytearray(file.read_bytes())
        data[-100] ^= 255
        file.write_bytes(data)
        self.assertEqual(self.prepare(again=True)['items'][0]['state'], 'prepared')
        self.assertNotEqual(file.read_bytes(), bytes(data))

    def test_overcue_files_are_never_touched(self):
        path, _ = self.track(1)
        other = self.usb / 'CDJMODS/stems/0123456789abcdef/overcue-manifest.json'
        other.parent.mkdir(parents=True)
        other.write_text('{"writer": {"name": "OverCue"}}')
        index = self.usb / 'CDJMODS/index.json'
        index.write_text(json.dumps({'schema': 'overcue-index/1', 'tracks': {'1': {'bundle': '0123456789abcdef', 'file_path': '/Contents/A/one.flac'}}}))
        before = {file: file.read_bytes() for file in (other, index)}
        self.assertEqual(self.prepare()['prepared'], 1)  # another writer's OverCue set does not stand in the way
        self.assertEqual({file: file.read_bytes() for file in before}, before)
        self.assertEqual(sorted(p.name for p in (self.usb / 'CDJMODS').iterdir()), ['index.json', 'stems'])

    def test_stems_of_another_length_and_a_missing_one_are_refused(self):
        self.track(1)
        sf.write(self.stems / 'bass.wav', np.zeros((1000, 2), np.int16), RATE)
        self.assertRegex(self.prepare()['items'][0]['error'], 'bass.wav is not as long as the track')
        (self.stems / 'bass.wav').unlink()
        with self.assertRaisesRegex(ValueError, 'needs one bass file'):
            self.prepare()
        self.assertFalse((self.usb / 'XZ_STEMS').exists())

    def test_cancelling_leaves_no_half_written_set(self):
        self.track(1)

        class Stop(ProcessJob):
            def progress(self, stage, message, **details):
                if stage == 'verify':
                    raise Cancelled('Cancelled')
        with self.assertRaises(Cancelled):
            self.prepare(Stop())
        self.assertEqual([p.name for p in (self.usb / 'XZ_STEMS').iterdir()], ['.xz-mods.lock'])

    def test_a_full_usb_is_said_before_anything_is_written(self):
        self.track(1)
        with mock.patch('builder.raw4_writer.shutil.disk_usage', return_value=mock.Mock(free=1000)), \
             mock.patch('builder.engines.require_scratch'):
            self.assertRegex(self.prepare()['items'][0]['error'], 'Not enough USB space')
        self.assertFalse((self.usb / 'XZ_STEMS/index.json').exists())

    def test_the_command_prepares_a_playlist(self):
        self.track(1)
        text = io.StringIO()
        with contextlib.redirect_stdout(text), contextlib.redirect_stderr(io.StringIO()), mock.patch.object(raw4, 'Console', ProcessJob):
            code = raw4.main(['--usb', str(self.usb), '--playlist', 'Set', '--stems', str(self.stems), '--resources', str(self.resources),
                              '--data', str(self.root / 'data')])
        self.assertEqual(code, 0, text.getvalue())
        self.assertRegex(text.getvalue(), r'prepared .* MiB  /Contents/A/one.flac\n1 prepared, 0 already there, 0 failed')


if __name__ == '__main__':
    unittest.main()
