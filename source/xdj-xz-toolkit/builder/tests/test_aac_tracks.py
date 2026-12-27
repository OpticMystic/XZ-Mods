"""AAC (M4A) tracks through the stem pipeline: the native helper, the index entry, and an import end to end.

The fixtures are real files (mods/audio/tests/fixtures, mods/audio/PROVENANCE.md). XZ_AUDIO_HELPER names the built
helper; XZ_OVERCUE_CHECK the built checker, which is the player's own reader (mods/audio/overcue_file.c).
"""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from builder import cache, overcue_writer, rekordbox_pdb, service, stem_import, stem_library
from builder.tests.pdb_fixture import write_export
from builder.tests.test_overcue_writer import QuietJob, render_roles

try:
    import numpy as np
    import soundfile as sf
except ImportError as exc:
    np, AUDIO_MISSING = None, f'numpy, scipy and soundfile are needed for real-audio tests ({exc})'
else:
    AUDIO_MISSING = ''

BUILDER = Path(__file__).resolve().parents[1]
FIXTURES = BUILDER.parent / 'mods/audio/tests/fixtures'
STEREO, MONO = FIXTURES / 'apple-aac-lc.m4a', FIXTURES / 'ffmpeg-aac-lc-48k-mono.m4a'
# SHA-256 of the Apple fixture's samples: the same on Mac (Apple silicon and Intel), Linux and the ARM build under qemu.
GOLDEN = 'b6bf70bc88a3e9df21002d2be4b1faed47f775852b04ffd57fd4f5cb39039e84'
HELPER, CHECKER = os.environ.get('XZ_AUDIO_HELPER'), os.environ.get('XZ_OVERCUE_CHECK')


def decode(path, folder):
    """The helper's 16-bit stereo samples of a track, as raw bytes."""
    target = Path(folder) / (Path(path).name + '.wav')
    subprocess.run([HELPER, 'convert', str(path), str(target)], check=True, capture_output=True)
    return target.read_bytes()[44:]


class ProcessJob(QuietJob):
    """Runs builder child scripts with this interpreter; -I is dropped so test site-packages stay visible."""

    def run(self, argv, *, cwd=None, env=None):
        result = subprocess.run([str(arg) for arg in argv if arg != '-I'], cwd=cwd, env=env, capture_output=True,
                                text=True, encoding='utf-8', errors='replace')
        if result.returncode:
            raise RuntimeError(f'Process failed ({result.returncode}): {result.stdout}{result.stderr}')
        return result.stdout


class ServiceFormatsTests(unittest.TestCase):
    def test_service_status_advertises_aac_source_format(self):
        self.assertIn('AAC', service.SOURCE_FORMATS)
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {'XZ_BUILDER_RESOURCES': tmp}):
            st = service.status()
        self.assertIn('AAC', st['stem_builder']['source_formats'])
        self.assertIn('AAC', st['limits']['source_formats'])


@unittest.skipUnless(HELPER, 'Set XZ_AUDIO_HELPER to the built native audio helper')
class HelperTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_every_frame_of_the_file_is_kept(self):
        """54 access units of 1024 frames: an Apple file's 2112 frames of encoder delay and its padding stay in."""
        info = cache.inspect_audio(STEREO)
        self.assertEqual((info['format'], info['sample_rate'], info['channels'], info['source_channels'], info['source_bits']),
                         ('aac', 44100, 2, 2, 16))
        self.assertEqual((info['frames'], info['source_frames'], info['file_bytes']), (54 * 1024, 54 * 1024, STEREO.stat().st_size))
        self.assertEqual(hashlib.sha256(decode(STEREO, self.root)).hexdigest(), GOLDEN)

    def test_a_mono_48_khz_track_plays_on_both_channels(self):
        info = cache.inspect_audio(MONO)
        self.assertEqual((info['format'], info['sample_rate'], info['channels'], info['source_channels'], info['source_frames']),
                         ('aac', 48000, 2, 1, 72 * 1024))
        self.assertEqual(info['frames'], cache.frames_at_44100(72 * 1024, 48000))
        pcm = decode(MONO, self.root)
        self.assertEqual(len(pcm), 72 * 1024 * 4)
        self.assertTrue(any(pcm))
        self.assertEqual(pcm[0::4] + pcm[1::4], pcm[2::4] + pcm[3::4])

    def test_the_other_suffixes_and_disguised_files(self):
        for suffix in ('.mp4', '.aac', '.M4A'):
            path = self.root / ('song' + suffix)
            shutil.copyfile(STEREO, path)
            self.assertEqual(cache.inspect_audio(path)['format'], 'aac')
        shutil.copyfile(STEREO, self.root / 'song.mp3')
        with self.assertRaisesRegex(ValueError, r'song\.mp3 holds AAC audio, although its name ends in \.mp3'):
            cache.inspect_audio(self.root / 'song.mp3')

    def test_what_the_player_does_not_read_is_refused_by_name(self):
        whole = STEREO.read_bytes()
        files = {'raw.aac': b'\xff\xf1\x50\x80\x02\x1f\xfc' + bytes(200),
                 'tagged.aac': b'ID3\4\0\0\0\0\0\x0a' + bytes(10) + b'\xff\xf1\x50\x80\x02\x1f\xfc' + bytes(200),
                 'cut.m4a': whole[:-4000], 'headless.m4a': whole[:28] + bytes(100), 'noise.m4a': bytes(range(200))}
        for name, data in files.items():
            (self.root / name).write_bytes(data)
        cases = [(FIXTURES / 'apple-alac.m4a', r'apple-alac\.m4a holds Apple Lossless audio'),
                 (FIXTURES / 'apple-he-aac.m4a', r'apple-he-aac\.m4a holds HE-AAC'),
                 (self.root / 'raw.aac', r'raw\.aac holds a type of AAC XZ Mods does not read \(a raw AAC stream\)'),
                 (self.root / 'tagged.aac', r'tagged\.aac holds a type of AAC XZ Mods does not read'),
                 (self.root / 'cut.m4a', r'cut\.m4a ends early or is damaged'),
                 (self.root / 'headless.m4a', r'headless\.m4a could not be read \(no AAC audio track'),
                 (self.root / 'noise.m4a', r'noise\.m4a is not WAV, AIFF, FLAC, MP3 or AAC audio')]
        for path, reason in cases:
            with self.subTest(path.name), self.assertRaisesRegex(ValueError, reason):
                cache.inspect_audio(path)
            target = self.root / 'none.wav'
            self.assertEqual(subprocess.run([HELPER, 'convert', str(path), str(target)], capture_output=True).returncode, 1)
            self.assertFalse(target.exists())



class IndexTests(unittest.TestCase):
    """What the player reads about an M4A track before it opens a stem."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / 'USB'
        (self.root / 'Contents').mkdir(parents=True)
        shutil.copyfile(STEREO, self.root / 'Contents/a.m4a')
        self.sha, self.size = hashlib.sha256(STEREO.read_bytes()).hexdigest(), STEREO.stat().st_size

    def publish(self, name, size, codec='m4a'):
        render_roles(Path(self.temp.name) / name, 40000)
        return overcue_writer.publish(self.root, '/Contents/a.m4a', 12, self.sha, codec, Path(self.temp.name) / name, 'test-model',
                                      '0.0-test', QuietJob(), source={'sample_rate': 44100, 'mp3': None, 'size': size})

    def entry(self):
        return json.loads((self.root / 'CDJMODS/index.json').read_text())['tracks']['12']

    def test_entry_and_manifest_name_the_source(self):
        receipt = self.publish('roles', self.size)
        entry = self.entry()
        self.assertEqual((entry['file_path'], entry['source_sha256'], entry['source_size']), ('/Contents/a.m4a', self.sha, self.size))
        manifest = json.loads((self.root / 'CDJMODS/stems' / receipt['bundle'] / 'overcue-manifest.json').read_text())
        self.assertEqual(manifest['source'], {'file_path': '/Contents/a.m4a', 'sha256': self.sha, 'codec': 'aac', 'sample_rate': 44100,
                                              'aac': {'timeline': 'player'}})
        self.assertEqual(manifest['runtime']['latency_pad_frames'], 0)
        for codec in ('mp4', 'aac'):
            self.assertEqual(overcue_writer.source_record('/Contents/a', self.sha, codec)['codec'], 'aac')
        self.assertNotIn('aac', overcue_writer.source_record('/Contents/a', self.sha, 'flac'))

    def test_an_entry_without_a_size_gets_it_and_a_current_one_is_left(self):
        self.publish('old', None)
        self.assertNotIn('source_size', self.entry())
        self.assertFalse(self.publish('new', self.size)['reused'])
        self.assertEqual(self.entry()['source_size'], self.size)
        path = self.root / 'CDJMODS/index.json'
        before = path.read_bytes()
        self.assertTrue(self.publish('again', self.size)['reused'])
        self.assertTrue(self.publish('unknown', None)['reused'])
        self.assertEqual(path.read_bytes(), before)

    def test_another_writers_entry_is_not_given_one(self):
        entry = {'bundle': 'b' * 16, 'file_path': '/Contents/a.m4a', 'source_sha256': self.sha}
        index = {'schema': 'overcue-index/1', 'tracks': {'12': entry}}
        self.assertEqual(overcue_writer.merge(index, 12, {**entry, 'source_size': self.size}, lambda bundle: False), (None, False))

    def test_the_library_offers_to_prepare_it(self):
        write_export(self.root.joinpath(*rekordbox_pdb.EXPORT_PDB), {12: '/Contents/a.m4a'})
        with patch.dict(os.environ, {'XZ_BUILDER_DATA': str(Path(self.temp.name) / 'data')}):
            page = stem_library.browse({'volume': str(self.root)}, QuietJob())
            self.assertEqual((page['tracks'][0]['stem_status'], page['tracks'][0]['can_generate']), ('missing', True))
            self.assertEqual(page['summary']['counts']['unsupported'], 0)
            self.publish('roles', self.size)
            row = stem_library.browse({'volume': str(self.root)}, QuietJob())['tracks'][0]
        self.assertEqual((row['stem_status'], row['can_generate'], row['needs_regeneration'], row['timeline']), ('present', True, False, None))


@unittest.skipIf(np is None, AUDIO_MISSING)
@unittest.skipUnless(HELPER and CHECKER, 'Set XZ_AUDIO_HELPER and XZ_OVERCUE_CHECK to the built helpers')
class PipelineTests(unittest.TestCase):
    """Real M4A in, 44.1 kHz FLAC set out, accepted by the player's reader."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.usb, self.data, self.resources = self.root / 'USB café', self.root / 'data', self.root / 'resources'
        (self.resources / 'inference').mkdir(parents=True)
        for name in ('grouped_stems.py', 'overcue_roles.py', 'stem_align.py', 'overcue_flac_pack.py', 'resample_source.py', 'stem_waveforms.py'):
            shutil.copyfile(BUILDER / name, self.resources / 'inference' / name)
        for program, name in ((HELPER, 'xz-audio-helper'), (CHECKER, 'xz-overcue-check')):
            shutil.copy(program, self.resources / (name + ('.exe' if os.name == 'nt' else '')))
        for patcher in (patch.dict(os.environ, {'XZ_BUILDER_DATA': str(self.data), 'XZ_BUILDER_RESOURCES': str(self.resources)}),
                        patch.object(stem_import, 'import_python', lambda job, resources: Path(sys.executable)),
                        patch('builder.engines.engine_python', lambda: Path(sys.executable)),
                        patch('builder.managed_usb.check_target')):
            patcher.start()
            self.addCleanup(patcher.stop)

    def track(self, fixture):
        file_path = '/Contents/Artist/Söng.m4a'
        write_export(self.usb.joinpath(*rekordbox_pdb.EXPORT_PDB), {7: file_path})
        source = self.usb / file_path.lstrip('/')
        source.parent.mkdir(parents=True)
        shutil.copyfile(fixture, source)
        return source, file_path

    def split(self, mix):
        """Three parts that add up to the mix, sample for sample."""
        low, voice = mix // 3, mix // 4
        return {'vocals': voice, 'drums': low, 'bass': mix - low - voice}

    def full_mix(self, source, receipt):
        """The set's full mix as the player reads it, undone the headroom, after every page and hash was checked."""
        checked = json.loads(ProcessJob().run([CHECKER, source]))
        self.assertTrue(checked['all_pages_verified'] and checked['source_identity_verified'])
        self.assertEqual((checked['sample_rate'], checked['frames']), (44100, receipt['frames']))
        folder = self.usb / 'CDJMODS/stems' / receipt['bundle']
        data = (folder / 'stems-sidecar-full-mix.s16le.pgz').read_bytes()
        pages = struct.unpack_from('>I', data, 12)[0]
        parts = [struct.unpack_from('>QI', data, 24 + 48 * page) for page in range(pages)]
        pcm = np.concatenate([sf.read(io.BytesIO(data[at:at + size]), dtype='int16', always_2d=True)[0] for at, size in parts])
        manifest = json.loads((folder / 'overcue-manifest.json').read_text(encoding='utf-8'))
        return pcm / manifest['runtime']['headroom_gain'], manifest

    def test_separated_stems_sit_on_the_decks_own_samples(self):
        """service.import_stems and a separation share prepare_stems: the M4A is decoded, the roles rendered, the set written."""
        source, file_path = self.track(STEREO)
        mix = np.frombuffer(decode(STEREO, self.root), '<i2').reshape(-1, 2)
        parts = self.split(mix)
        for name, pcm in (('vocals', parts['vocals']), ('harmonics', parts['bass'])):
            sf.write(self.root / f'{name}.wav', pcm, 44100, subtype='PCM_16')
        original = source.read_bytes()
        receipt = service.dispatch({'method': 'import_stems', 'source': str(source), 'separation_id': 'synthetic-v1',
                                    'vocals': str(self.root / 'vocals.wav'), 'harmonics': str(self.root / 'harmonics.wav')}, ProcessJob())
        self.assertEqual((receipt['file_path'], receipt['frames'], receipt['verified']), (file_path, len(mix), True))
        self.assertEqual(source.read_bytes(), original)
        stored, manifest = self.full_mix(source, receipt)
        self.assertLessEqual(np.abs(stored - mix).max(), 1 / manifest['runtime']['headroom_gain'])
        self.assertEqual(manifest['source']['codec'], 'aac')
        entry = json.loads((self.usb / 'CDJMODS/index.json').read_text(encoding='utf-8'))['tracks']['7']
        self.assertEqual((entry['source_size'], entry['source_sha256']), (len(original), hashlib.sha256(original).hexdigest()))
        # A retagged file is another file: the player's reader refuses the set until it is prepared again.
        source.write_bytes(original + bytes(16))
        self.assertNotEqual(subprocess.run([CHECKER, str(source)], capture_output=True).returncode, 0)

    def test_a_48_khz_track_is_resampled_once(self):
        source, _ = self.track(MONO)
        frames = cache.inspect_audio(source)['frames']
        silence = np.zeros((frames, 2), 'int16')
        for name in ('vocals', 'harmonics'):
            sf.write(self.root / f'{name}.wav', silence, 44100, subtype='PCM_16')
        receipt = service.dispatch({'method': 'import_stems', 'source': str(source), 'separation_id': 'synthetic-v1',
                                    'vocals': str(self.root / 'vocals.wav'), 'harmonics': str(self.root / 'harmonics.wav')}, ProcessJob())
        stored, manifest = self.full_mix(source, receipt)
        self.assertEqual((len(stored), manifest['source']['sample_rate']), (frames, 48000))
        self.assertEqual(frames, -(-72 * 1024 * 44100 // 48000))

    def test_stems_from_another_tool_line_up_with_an_m4a(self):
        """The other tool trimmed the encoder's 2112 frames: the import finds them again."""
        source, file_path = self.track(STEREO)
        mix = np.frombuffer(decode(STEREO, self.root), '<i2').reshape(-1, 2)
        files = []
        for name, group in (('vocals', 'vocals'), ('drums', 'drums'), ('bass', 'harmonics')):
            path = self.root / f'part {name}.wav'
            sf.write(path, self.split(mix)[name][2112:], 44100, subtype='PCM_16')
            files.append({'path': str(path), 'group': group})
        request = {'volume': str(self.usb), 'expected_identity': {}, 'file_path': file_path, 'files': files}
        plan = stem_import.plan(request, ProcessJob(), self.resources)
        self.assertEqual((plan['track_frames'], plan['alignment']['verdict'], plan['alignment']['offset_samples']), (len(mix), 'aligned', -2112))
        receipt = stem_import.import_groups({**request, **plan['import_request'], 'fit_length': plan['fit_length']}, ProcessJob(), self.resources)
        self.assertEqual((receipt['frames'], receipt['separation']['alignment']['offset_samples']), (len(mix), -2112))
        self.full_mix(source, receipt)


if __name__ == '__main__':
    unittest.main()
