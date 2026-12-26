"""Four-stem sets: encoding (NumPy and soundfile), writing, replacing, resuming, removing and reporting them."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import wave

from builder import cache, engines, four_stems, managed_usb, overcue_index_v2, overcue_writer as writer, service, stem_batch, stem_estimate, stem_library
from builder.jobs import Cancelled
from builder.tests.test_overcue_writer import QuietJob, render_roles

try:
    import numpy as np
    import soundfile  # noqa: F401  four_stem_pack needs it
except ImportError:
    np = None
PACK = Path(__file__).resolve().parents[1] / 'four_stem_pack.py'
FRAMES = 4000


class CheckerJob(QuietJob):
    """Answers for xz-overcue-check --stem; verify_four_stems.py runs the real one."""

    def __init__(self):
        self.checked, self.fail, self.cancel_at, self.frames = [], None, None, FRAMES

    def progress(self, stage, message, **details):
        if stage == self.cancel_at:
            raise Cancelled()

    def run(self, argv, **kwargs):
        self.checked.append(Path(argv[2]).name)
        if self.fail == Path(argv[2]).name:
            raise RuntimeError("Stem file failed the player's Ogg Vorbis check.")
        return json.dumps({'verified': True, 'frames': self.frames})


def packed(folder, seed=0):
    """Stand-in for four_stem_pack.py output."""
    folder.mkdir()
    stems = {}
    for number, role in enumerate(four_stems.ROLES):
        data = bytes((i * (number + 3) + seed) % 251 for i in range(3000 + number))
        (folder / f'{role}.ogg').write_bytes(data)
        stems[role] = {'file': f'{role}.ogg', 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'snr_db': 30.0}
    (folder / 'result.json').write_text(json.dumps({'frames': FRAMES, 'sample_rate': 44100, 'channels': 2, 'codec': 'vorbis',
                                                    'quality': 0.8, 'gain': 1.0, 'stems': stems}))
    return folder


class UsbCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='xz-four-stems-')
        self.addCleanup(temp.cleanup)
        self.temp = Path(temp.name).resolve()
        self.usb = self.temp / 'USB'
        self.job = CheckerJob()
        self.resources = self.temp / 'resources'
        self.count = 0

    def track(self, name, data):
        path = f'/Contents/Artist/{name}'
        source = self.usb / path[1:]
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_bytes(data)
        return path, source, hashlib.sha256(data).hexdigest()

    def publish(self, track, seed=0, job=None):
        self.count += 1
        folder = packed(self.temp / f'packed-{self.count}', seed)
        path, source, sha = track
        return four_stems.publish(self.usb, path, source, sha, folder, 'model', '1.2.3', job or self.job, self.resources)

    def three(self, track, track_id=1, seed=0):
        self.count += 1
        path, source, sha = track
        roles = self.temp / f'roles-{self.count}'
        render_roles(roles, FRAMES, seed)
        return writer.publish(self.usb, path, track_id, sha, 'wav', roles, 'model', '1.2.3', self.job)

    def foreign(self, source, folder='Somebody - Track'):
        value, size = four_stems.fingerprint(source)
        target = self.usb / 'STEMS' / folder
        target.mkdir(parents=True)
        for role in four_stems.ROLES:
            (target / f'{role}.ogg').write_bytes(b'theirs ' + role.encode())
        (target / 'source.json').write_text(json.dumps({'fp': value, 'size': size}))
        return target

    def index(self):
        return writer.read_index(self.usb / 'CDJMODS')[0]

    def snapshot(self):
        return {str(path.relative_to(self.usb)): path.read_bytes() for path in self.usb.rglob('*') if path.is_file()}

    def folders(self):
        return sorted(path.name for path in (self.usb / 'STEMS').iterdir())


class RequestTests(unittest.TestCase):
    def test_three_stems_unless_four_are_asked_for(self):
        for request, count in (({}, 3), ({'stem_count': None}, 3), ({'stem_count': 3}, 3), ({'stem_count': 4}, 4),
                               ({'stem_count': 4, 'stem_sample_rate': 44100}, 4), ({'stem_count': 3, 'stem_sample_rate': 96000}, 3)):
            self.assertEqual(four_stems.requested_count(request), count)
        for value in (2, 5, '4', 4.0, True):
            with self.assertRaisesRegex(ValueError, '3 or 4'):
                four_stems.requested_count({'stem_count': value})
        with self.assertRaisesRegex(ValueError, 'XDJ-XZ only'):
            four_stems.requested_count({'stem_count': 4, 'stem_sample_rate': 96000})


class FingerprintTests(UsbCase):
    def test_fnv1a_over_the_size_line_and_three_windows(self):
        def fnv(*chunks):
            value = 14695981039346656037
            for byte in b''.join(chunks):
                value = (value ^ byte) * 1099511628211 & (1 << 64) - 1
            return f'fnv1a64:{value:016x}'
        self.assertEqual(fnv(b'a'), 'fnv1a64:af63dc4c8601ec8c')
        for size in (0, 1, 65535, 65536, 65537, 100001, 300000):
            data = bytes(i * 7 % 253 for i in range(size))
            _, source, _ = self.track('t.wav', data)
            middle, end = max(0, size // 2 - 32768), max(0, size - 65536)
            self.assertEqual(four_stems.fingerprint(source),
                             (fnv(b'%d\n' % size, data[:65536], data[middle:middle + 65536], data[end:]), size))


class PublishTests(UsbCase):
    def test_writes_a_set_the_player_can_match(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        original = track[1].read_bytes()
        receipt = self.publish(track)
        value, size = four_stems.fingerprint(track[1])
        folder = self.usb / 'STEMS' / value[8:]
        self.assertEqual(self.folders(), [folder.name])
        self.assertEqual(sorted(path.name for path in folder.iterdir()), ['bass.ogg', 'drums.ogg', 'other.ogg', 'source.json', 'vocals.ogg'])
        card = json.loads((folder / 'source.json').read_bytes())
        self.assertEqual((card['fp'], card['size'], card['writer']['name'], card['source']['file_path']), (value, size, 'XZ Mods', track[0]))
        self.assertRegex(card['fp'], r'^fnv1a64:[0-9a-f]{16}$')
        self.assertEqual((receipt['stem_count'], receipt['frames'], receipt['reused'], receipt['replaced_previous'], receipt['verified']),
                         (4, FRAMES, False, False, True))
        self.assertEqual(receipt['stored_bytes'], sum((folder / f'{role}.ogg').stat().st_size for role in four_stems.ROLES))
        self.assertEqual(sorted(self.job.checked), sorted(f'{role}.ogg' for role in four_stems.ROLES))
        self.assertEqual(track[1].read_bytes(), original)
        self.assertFalse((self.usb / 'CDJMODS/index.json').exists())
        checked = four_stems.verify(four_stems.playing(track[1]), self.job, self.resources)
        self.assertEqual((checked['verified_stems'], checked['frames'], checked['source_identity_verified']), (4, FRAMES, True))

    def test_a_checked_set_gets_its_name_in_one_rename(self):
        # A FAT32 USB on a Mac has no exclusive rename: cache._publish_new copies there, file by file.
        track = self.track('Track.wav', b'original audio' * 9000)
        rename, seen = os.rename, []
        def watched(source, target):
            rename(source, target)
            if Path(target).is_dir():
                seen.append((Path(target).name, len(list(Path(target).iterdir()))))
        with patch.object(cache, '_publish_new', cache._publish_fat_new), patch.object(os, 'rename', watched):
            for _ in range(2):
                name = self.publish(track)['set']
        self.assertEqual([entry for entry in seen if entry[0] == name], [(name, 5)] * 2)

    def test_replaces_its_own_set_and_a_retagged_track_s(self):
        track = self.track('Track.wav', b'first tags' * 9000)
        old = self.publish(track)['set']
        again = self.publish(track, seed=9)
        self.assertEqual((again['set'], again['replaced_previous']), (old, True))
        self.assertEqual((self.usb / 'STEMS' / old / 'bass.ogg').read_bytes(), (self.temp / 'packed-2/bass.ogg').read_bytes())
        self.assertEqual(self.folders(), [old])
        other = self.track('Other.wav', b'another track' * 9000)
        kept = self.publish(other)['set']
        retagged = self.track('Track.wav', b'other tags' * 9001)
        self.assertEqual(four_stems.matching(four_stems.read_sets(self.usb), retagged[1]), [])
        new = self.publish(retagged)['set']
        self.assertNotEqual(new, old)
        self.assertEqual(self.folders(), sorted([kept, new]))

    def test_a_set_that_cannot_take_its_place_gives_it_back(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        self.publish(track)
        before = self.snapshot()
        with patch.object(four_stems, '_place', side_effect=OSError('No space left on device')), self.assertRaisesRegex(OSError, 'No space'):
            self.publish(track, seed=9)
        self.assertEqual(self.snapshot(), before)

    def test_a_copy_of_the_older_file_keeps_its_set(self):
        track, copy = self.track('Track.wav', b'first tags' * 9000), self.track('Copy.wav', b'first tags' * 9000)
        old = self.publish(track)['set']
        self.assertEqual(four_stems.playing(copy[1]).folder.name, old)
        retagged = self.track('Track.wav', b'other tags' * 9001)
        new = self.publish(retagged)['set']
        self.assertEqual(self.folders(), sorted([old, new]))
        self.assertEqual(four_stems.playing(copy[1]).folder.name, old)
        # The same when the changed track gets three stems.
        again = self.track('Track.wav', b'third tags' * 9002)
        self.assertEqual(four_stems.remove(self.usb, again[0], again[1]), [new])
        self.assertEqual(four_stems.playing(copy[1]).folder.name, old)

    def test_another_app_s_set_is_never_replaced(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        theirs = self.foreign(track[1])
        before = self.snapshot()
        with self.assertRaisesRegex(ValueError, 'Another app'):
            four_stems.check_writable(self.usb, track[0], track[1], track[2])
        with self.assertRaisesRegex(ValueError, 'Another app'):
            self.publish(track)
        after = self.snapshot()
        after.pop('CDJMODS/.xz-mods.lock', None)
        self.assertEqual(after, before)
        # A folder that has our name but not our card is theirs too; one with only macOS dot files is free.
        named = theirs.rename(theirs.with_name(four_stems.fingerprint(track[1])[0][8:]))
        (named / 'source.json').unlink()
        with self.assertRaisesRegex(ValueError, 'Another app'):
            self.publish(track)
        for role in four_stems.ROLES:
            (named / f'{role}.ogg').unlink()
        (named / '._source.json').write_bytes(b'\0\5\26\7')
        self.assertTrue(self.publish(track)['verified'])

    def test_unreadable_cards_links_and_dot_folders_are_ignored(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        for name, text in (('broken', '{'), ('list', '[]'), ('no size', '{"fp":"fnv1a64:0"}'), ('.hidden', '{"fp":"fnv1a64:0","size":1}')):
            (self.usb / 'STEMS' / name).mkdir(parents=True)
            (self.usb / 'STEMS' / name / 'source.json').write_text(text)
        (self.usb / 'STEMS/empty').mkdir()
        self.assertEqual(four_stems.read_sets(self.usb), [])
        self.publish(track)
        self.assertEqual(len(four_stems.read_sets(self.usb)), 1)

    def test_a_failed_check_or_a_cancel_leaves_the_usb_as_it_was(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        self.three(track)
        self.publish(self.track('Other.wav', b'another track' * 9000))
        before = self.snapshot()
        self.job.fail = 'vocals.ogg'
        with self.assertRaisesRegex(RuntimeError, 'Ogg Vorbis'):
            self.publish(track)
        self.assertEqual(self.snapshot(), before)
        self.job.fail, self.job.frames = None, FRAMES - 1
        with self.assertRaisesRegex(ValueError, 'length'):
            self.publish(track)
        self.assertEqual(self.snapshot(), before)
        self.job.frames = FRAMES
        def flipped(pairs, job, copy=writer.copy_with_progress):
            copy(pairs, job)
            data = pairs[0][1].read_bytes()
            pairs[0][1].write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        with patch.object(writer, 'copy_with_progress', flipped), self.assertRaisesRegex(ValueError, 'changed while'):
            self.publish(track)
        self.assertEqual(self.snapshot(), before)
        for stage in ('pack', 'verify'):
            self.job.cancel_at = stage
            with self.assertRaises(Cancelled):
                self.publish(track)
            self.assertEqual(self.snapshot(), before)
        self.job.cancel_at = None
        folder = packed(self.temp / 'damaged')
        (folder / 'bass.ogg').write_bytes(b'short')
        with self.assertRaisesRegex(ValueError, 'bass.ogg'):
            four_stems.publish(self.usb, *track, folder, 'model', '1', self.job, self.resources)
        self.assertEqual(self.snapshot(), before)

    def test_interrupted_runs_are_finished_or_undone_by_the_next_one(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        mine = self.publish(track)['set']
        base = self.usb / 'STEMS'
        # Stopped between the two renames of a replacement: the old set comes back. Its staging folder goes.
        os.rename(base / mine, base / f'.xz-mods-replaced-{mine}')
        (base / '.xz-mods-staging-abc').mkdir()
        (base / '.xz-mods-staging-abc/drums.ogg').write_bytes(b'half')
        self.assertIsNone(four_stems.playing(track[1]))
        other = self.track('Other.wav', b'another track' * 9000)
        theirs = self.publish(other)['set']
        self.assertEqual(self.folders(), sorted([mine, theirs]))
        self.assertIsNotNone(four_stems.playing(track[1]))
        # Stopped after the new set was in place: the old one is deleted.
        shutil.copytree(base / mine, base / f'.xz-mods-replaced-{mine}')
        self.publish(other)
        self.assertEqual(self.folders(), sorted([mine, theirs]))

    def test_three_stems_left_half_deleted_do_not_stay_on_the_usb(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        leftover = self.usb / 'CDJMODS/stems/.xz-mods-staging-replaced-0123456789abcdef-1'
        def stop_while_deleting():
            leftover.mkdir(parents=True, exist_ok=True)
            (leftover / 'stems-sidecar-full-mix.s16le.pgz').write_bytes(b'half')
        stop_while_deleting()
        self.publish(track)
        self.assertFalse(leftover.exists())
        self.three(track)
        stop_while_deleting()
        self.assertTrue(four_stems.resume(self.usb, *track, self.job, self.resources)['reused'])
        self.assertFalse(leftover.exists())


class CoexistenceTests(UsbCase):
    """The player asks for a set only when no OverCue entry names the track, by path or by audio."""

    def test_four_stems_take_over_from_xz_mods_three_and_back(self):
        (self.usb / 'CDJMODS/index-v2').mkdir(parents=True)
        track, other = self.track('Track.wav', b'original audio' * 9000), self.track('Other.wav', b'another track' * 9000)
        three, kept = self.three(track, 1), self.three(other, 2, seed=5)
        receipt = self.publish(track)
        self.assertEqual((receipt['replaced_previous'], receipt['removed_previous']), (True, [three['bundle']]))
        self.assertEqual([entry['file_path'] for entry in self.index()['tracks'].values()], [other[0]])
        self.assertEqual([path.name for path in (self.usb / 'CDJMODS/stems').iterdir()], [kept['bundle']])
        active = overcue_index_v2.read(self.usb / 'CDJMODS/index-v2')
        self.assertEqual({track_id for _, track_id in active}, {2})
        self.assertFalse((self.usb / 'CDJMODS/index-v2-pending').exists())
        self.assertIsNotNone(four_stems.playing(track[1]))
        # Three stems again: the player would take them first, so the set only wastes space.
        self.three(track, 1)
        self.assertIsNone(four_stems.playing(track[1]))
        self.assertEqual(four_stems.remove(self.usb, track[0], track[1]), [receipt['set']])
        self.assertEqual(self.folders(), [])
        self.assertEqual(len(self.index()['tracks']), 2)

    def test_a_copy_of_the_track_under_another_path_loses_its_entry_too(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        copy = self.track('Copy.wav', b'original audio' * 9000)
        self.three(copy, 7)
        self.publish(track)
        self.assertEqual(self.index()['tracks'], {})

    def test_another_writer_s_overcue_stems_stop_the_job_before_and_during_it(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        bundle = self.three(track)['bundle']
        manifest = self.usb / 'CDJMODS/stems' / bundle / 'overcue-manifest.json'
        card = json.loads(manifest.read_bytes())
        card['writer'] = {'name': 'OverCue Desktop'}
        manifest.write_text(json.dumps(card))
        before = self.snapshot()
        for action in (lambda: four_stems.check_writable(self.usb, track[0], track[1], track[2]), lambda: self.publish(track)):
            with self.assertRaisesRegex(ValueError, writer.REFUSAL[:20]):
                action()
            self.assertEqual(self.snapshot(), before)

    def test_an_index_another_app_writes_meanwhile_is_not_overwritten(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        self.three(track)
        index = self.usb / 'CDJMODS/index.json'
        theirs = json.dumps({**json.loads(index.read_bytes()), 'note': 'theirs'}).encode()
        job = CheckerJob()
        job.check = lambda: index.write_bytes(theirs)
        with self.assertRaisesRegex(ValueError, 'changed while'):
            writer.remove_entries(self.usb / 'CDJMODS', track[0], track[2], job)
        self.assertEqual(index.read_bytes(), theirs)
        self.assertEqual(len(list((self.usb / 'CDJMODS/stems').iterdir())), 1)

    def test_a_request_for_four_checks_the_usb_before_it_separates(self):
        track, theirs = self.track('Track.wav', b'original audio' * 9000), self.track('Theirs.wav', b'another track' * 9000)
        self.foreign(theirs[1])
        self.three(track)
        self.publish(track)
        self.three(track)
        def separate(asked):
            path, source, sha = asked
            located = SimpleNamespace(usb_root=self.usb, file_path=path, source=source, sha256=sha, track_id=1, frames=FRAMES)
            with patch.object(service, 'locate_track', return_value=located), patch.object(engines, '_separate', side_effect=AssertionError('separated')):
                return engines.separate({'source': str(source), 'preset': 'fast', 'stem_count': 4}, self.job, self.resources, engine=object())
        with self.assertRaisesRegex(ValueError, 'Another app'):
            separate(theirs)
        # The set of an earlier run is still good: only the three stems are left to remove.
        self.assertTrue(separate(track)['reused'])
        self.assertIsNotNone(four_stems.playing(track[1]))
        with patch.object(shutil, 'disk_usage', return_value=SimpleNamespace(free=1000)), self.assertRaisesRegex(ValueError, 'Not enough USB space'):
            separate(self.track('New.wav', b'new track' * 9000))

    def test_a_run_cut_before_the_index_change_is_finished_without_separating_again(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        self.three(track)
        self.assertIsNone(four_stems.resume(self.usb, *track, self.job, self.resources))
        with patch.object(writer, 'remove_entries', side_effect=OSError('USB removed')):
            with self.assertRaisesRegex(OSError, 'USB removed'):
                self.publish(track)
        # The three stems still play until the next run.
        self.assertIsNone(four_stems.playing(track[1]))
        self.assertEqual(len(self.index()['tracks']), 1)
        done = four_stems.resume(self.usb, *track, self.job, self.resources)
        self.assertEqual((done['reused'], done['stem_count'], done['frames']), (True, 4, FRAMES))
        self.assertEqual(self.index()['tracks'], {})
        self.assertIsNotNone(four_stems.playing(track[1]))
        # A damaged set is separated again instead.
        self.three(track)
        (self.usb / 'STEMS' / done['set'] / 'bass.ogg').write_bytes(b'x')
        self.assertIsNone(four_stems.resume(self.usb, *track, self.job, self.resources))

    def test_verification_reports_damage(self):
        track = self.track('Track.wav', b'original audio' * 9000)
        folder = self.usb / 'STEMS' / self.publish(track)['set']
        item = four_stems.playing(track[1])
        bass = folder / 'bass.ogg'
        good = bass.read_bytes()
        bass.write_bytes(good[:-1] + bytes([good[-1] ^ 1]))
        with self.assertRaisesRegex(ValueError, 'does not match'):
            four_stems.verify(item, self.job, self.resources)
        bass.write_bytes(good[:-1])
        with self.assertRaisesRegex(ValueError, 'damaged'):
            four_stems.verify(item, self.job, self.resources)
        bass.unlink()
        with self.assertRaisesRegex(ValueError, 'missing'):
            four_stems.verify(item, self.job, self.resources)
        bass.write_bytes(good)
        self.foreign(track[1])
        with self.assertRaisesRegex(ValueError, 'Two sets'):
            four_stems.playing(track[1])


class LibraryTests(UsbCase):
    def rows(self, tracks, count):
        sets = four_stems.read_sets(self.usb)
        index = self.index()
        listed = [{'id': number, 'file_path': track[0], 'sample_rate': 44100} for number, track in enumerate(tracks, 1)]
        with patch.object(stem_library.cache, 'inspect_audio', return_value={'frames': FRAMES}):
            states = [stem_library.stem_status(self.usb, item, index, None, sets, count) for item in listed]
        prepared = {entry['file_path'] for entry in index.get('tracks', {}).values()}
        quick = [stem_library.quick_status(self.usb, item, prepared, None, sets, count) for item in listed]
        self.assertEqual(quick, [state['stem_status'] for state in states])
        return states, stem_library.library_summary(self.usb, listed, index, None, sets, count)

    def test_status_summary_and_other_apps_sets(self):
        three, four, theirs, none = (self.track(f'{name}.wav', name.encode() * 40000) for name in ('three', 'four', 'theirs', 'none'))
        self.three(three)
        self.publish(four)
        self.foreign(theirs[1])
        states, summary = self.rows((three, four, theirs, none), 4)
        self.assertEqual([(s['stem_status'], s.get('stem_count'), s.get('producer'), s['can_generate']) for s in states],
                         [('present', 3, 'xz-mods', True), ('present', 4, 'xz-mods', True), ('present', 4, 'another app', False), ('missing', None, None, True)])
        self.assertEqual((states[1]['page_codec'], states[1]['stem_sample_rate'], states[1]['stem_waveforms']), ('vorbis', 44100, False))
        self.assertEqual((summary['counts']['present'], summary['four_stem_tracks']), (3, 2))
        # With three stems chosen, another app's set changes nothing: the track can still get OverCue stems.
        states, summary = self.rows((three, four, theirs, none), 3)
        self.assertEqual([s['stem_status'] for s in states], ['present', 'present', 'missing', 'missing'])
        self.assertTrue(states[2]['can_generate'])
        self.assertEqual(summary['four_stem_tracks'], 1)
        used = stem_library.stems_on_usb(self.usb)
        self.assertEqual(used['tracks'], 3)
        self.assertGreater(used['bytes'], 12000)
        (self.usb / 'STEMS' / four_stems.fingerprint(four[1])[0][8:] / 'drums.ogg').unlink()
        states, _ = self.rows((three,), 4)
        with patch.object(stem_library.cache, 'inspect_audio', return_value={'frames': FRAMES}):
            broken = stem_library.stem_status(self.usb, {'id': 2, 'file_path': four[0], 'sample_rate': 44100}, self.index(), None, four_stems.read_sets(self.usb), 4)
        self.assertEqual(broken['stem_status'], 'error')

    def test_a_dj_s_own_stems_folder_is_not_counted(self):
        own = self.usb / 'STEMS/My acapellas'
        own.mkdir(parents=True)
        (own / 'acapella.wav').write_bytes(b'0' * 50000)
        self.assertEqual(stem_library.stems_on_usb(self.usb), {'tracks': 0, 'bytes': 0})
        self.publish(self.track('Track.wav', b'original audio' * 9000))
        used = stem_library.stems_on_usb(self.usb)
        self.assertEqual(used['tracks'], 1)
        self.assertLess(used['bytes'], 50000)
        self.assertEqual((own / 'acapella.wav').read_bytes(), b'0' * 50000)

    def test_a_copy_of_a_prepared_track_counts_as_prepared(self):
        track, copy = self.track('Track.wav', b'original audio' * 9000), self.track('Copy.wav', b'original audio' * 9000)
        self.publish(track)
        for count in (3, 4):
            _, summary = self.rows((track, copy), count)
            self.assertEqual((summary['counts']['present'], summary['counts']['missing']), (2, 0))

    def test_batch_upgrades_only_xz_mods_three_stems(self):
        ours = {'stem_count': 3, 'producer': 'xz-mods', 'can_generate': True}
        self.assertTrue(stem_batch.upgrade_count(ours, 4))
        self.assertFalse(stem_batch.upgrade_count(ours, 3))
        self.assertFalse(stem_batch.upgrade_count({**ours, 'stem_count': 4}, 4))
        self.assertFalse(stem_batch.upgrade_count({**ours, 'producer': 'OverCue', 'can_generate': False}, 4))
        # A CDJ-3000 batch prepares a four-stem track again, as those players need the 96 kHz stems.
        self.assertTrue(stem_batch.upgrade_rate({'stem_count': 4, 'producer': 'xz-mods', 'can_generate': True, 'stem_sample_rate': 44100}, 96000))

    def test_uninstall_removes_only_unchanged_sets_of_its_own(self):
        mine, edited, theirs = (self.track(f'{name}.wav', name.encode() * 40000) for name in ('mine', 'edited', 'theirs'))
        first, second = self.publish(mine)['set'], self.publish(edited)['set']
        foreign = self.foreign(theirs[1])
        (self.usb / 'STEMS' / second / 'bass.ogg').write_bytes(b'edited by somebody')
        plan = managed_usb.preview_uninstall_usb(self.usb, include_stems=True)
        paths = {item['path'] for item in plan['files']}
        self.assertEqual({p for p in paths if first in p}, {f'STEMS/{first}/{name}' for name in ('drums.ogg', 'other.ogg', 'vocals.ogg', 'bass.ogg', 'source.json')})
        self.assertEqual({p for p in paths if second in p}, {f'STEMS/{second}/{name}' for name in ('drums.ogg', 'other.ogg', 'vocals.ogg')})
        self.assertFalse(any(foreign.name in p for p in paths))
        self.assertEqual([item for item in managed_usb.preview_uninstall_usb(self.usb)['files'] if item['path'].startswith('STEMS')], [])
        managed_usb.uninstall_usb(self.usb, managed_usb.identity(self.usb), plan, self.job, include_stems=True)
        self.assertFalse((self.usb / 'STEMS' / first).exists())
        self.assertEqual(sorted(p.name for p in (self.usb / 'STEMS' / second).iterdir()), ['bass.ogg', 'source.json'])
        self.assertTrue((foreign / 'source.json').is_file())
        self.assertTrue(mine[1].is_file())

    def test_a_stopped_uninstall_can_be_finished(self):
        folder = self.usb / 'STEMS' / self.publish(self.track('Track.wav', b'original audio' * 9000))['set']
        job, seen = CheckerJob(), []
        def stop_before_the_last_file(stage, message, **details):
            seen.append(stage)
            if seen.count('uninstall') == 5:
                raise Cancelled()
        job.progress = stop_before_the_last_file
        def uninstall(job):
            plan = managed_usb.preview_uninstall_usb(self.usb, include_stems=True)
            managed_usb.uninstall_usb(self.usb, managed_usb.identity(self.usb), plan, job, include_stems=True)
        with self.assertRaises(Cancelled):
            uninstall(job)
        # The card goes last: without it the rest would pass for another app's.
        self.assertEqual([path.name for path in folder.iterdir()], ['source.json'])
        uninstall(self.job)
        self.assertFalse(folder.exists())


class EstimateTests(unittest.TestCase):
    def test_learns_from_sets_and_ignores_implausible_ones(self):
        with tempfile.TemporaryDirectory() as temp:
            prior = stem_estimate.estimate_four_stems(44100 * 240)
            self.assertEqual((prior['stem_count'], prior['learned']), (4, False))
            self.assertLess(prior['low_bytes'], prior['bytes'])
            self.assertLess(prior['bytes'], prior['high_bytes'])
            self.assertLess(prior['bytes'], stem_estimate.estimate_track(44100 * 240)['bytes'])
            self.assertFalse(stem_estimate.observe_four_stems(10**6, 44100 * 5, temp))
            self.assertFalse(stem_estimate.observe_four_stems(10**10, 44100 * 100, temp))
            for rate in (50000, 60000, 70000):
                self.assertTrue(stem_estimate.observe_four_stems(rate * 100, 44100 * 100, temp))
            model = stem_estimate.FourStemModel.load(temp)
            self.assertEqual((model.observations(), model.rate()), (3, 60000))
            self.assertGreater(stem_estimate.required_four_stem_bytes(44100 * 100, temp), 60000 * 100)
            (Path(temp) / stem_estimate.FOUR_STEM_MODEL_FILE).write_text('{')
            self.assertEqual(stem_estimate.FourStemModel.load(temp).observations(), 0)


@unittest.skipUnless(np is not None, 'NumPy and soundfile are needed to encode stems')
class PackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location('xz_four_stem_pack', PACK)
        cls.pack = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.pack)

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='xz-four-pack-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, name, samples, rate=44100, channels=2):
        path = self.root / f'{name}.wav'
        with wave.open(str(path), 'wb') as out:
            out.setnchannels(channels); out.setsampwidth(2); out.setframerate(rate)
            out.writeframes(np.clip(np.rint(samples), -32768, 32767).astype('<i2').tobytes())
        return path

    def parts(self, frames, level=0.2):
        t = np.arange(frames) / 44100
        rng = np.random.default_rng(4)
        beat = np.exp(-(np.arange(frames) % 11025) / 900.0)
        stems = {'drums': rng.normal(0, level / 3, (frames, 2)) * beat[:, None],
                 'other': np.stack([np.sin(2 * np.pi * 523 * t), np.sin(2 * np.pi * 659 * t)], 1) * level,
                 'vocals': np.stack([np.sin(2 * np.pi * 310 * t + np.sin(9 * t))] * 2, 1) * level,
                 'bass': np.stack([np.sin(2 * np.pi * 55 * t)] * 2, 1) * level}
        return stems, sum(stems.values())

    def render(self, stems, mix, gains=(1.0, 1.0, 1.0), name='out', **extra):
        paths = [self.write('mix', mix * 32768)]
        for role, gain in zip(('vocals', 'other', 'bass'), gains):
            paths += [self.write(role, stems[role] * 32767 * gain), gain]
        output = self.root / name
        return self.pack.render(*paths, output, **extra), output

    def decode(self, output):
        import soundfile as sf
        return {role: sf.read(str(output / f'{role}.ogg'), dtype='float32', always_2d=True)[0] for role in four_stems.ROLES}

    def test_four_stems_add_up_to_the_track_frame_for_frame(self):
        frames = 44100 * 4 + 137
        stems, mix = self.parts(frames)
        result, output = self.render(stems, mix, gains=(0.8, 1.5, 0.9))
        audio = self.decode(output)
        self.assertEqual(result['frames'], frames)
        self.assertEqual(set(result['stems']), set(four_stems.ROLES))
        for role in four_stems.ROLES:
            self.assertEqual(audio[role].shape, (frames, 2))
            difference = audio[role] - stems[role]
            self.assertLess(np.sqrt(np.mean(difference ** 2)), 0.01, role)
            self.assertEqual(hashlib.sha256((output / f'{role}.ogg').read_bytes()).hexdigest(), result['stems'][role]['sha256'])
        total = sum(audio.values())
        self.assertGreater(10 * np.log10(np.sum(mix ** 2) / np.sum((total - mix) ** 2)), 25)
        # Not one frame early or late: the correlation of the sum with the mix peaks at lag zero.
        lags = range(-3, 4)
        window = mix[1000:-1000, 0]
        scores = [float(np.dot(window, total[1000 + lag:len(total) - 1000 + lag, 0])) for lag in lags]
        self.assertEqual(lags[int(np.argmax(scores))], 0)

    def test_very_short_tracks_and_silence(self):
        for frames in (1, 2, 63, 1000, 5000):
            with self.subTest(frames=frames):
                stems, mix = self.parts(frames)
                result, output = self.render(stems, mix, name=f'short-{frames}')
                self.assertEqual({len(audio) for audio in self.decode(output).values()}, {frames})
        zero = {role: np.zeros((30000, 2)) for role in four_stems.ROLES}
        _, output = self.render(zero, zero['bass'], name='silence')
        self.assertEqual(max(float(np.abs(audio).max()) for audio in self.decode(output).values()), 0)

    def test_a_stem_past_full_scale_lowers_all_four_alike(self):
        stems, _ = self.parts(44100, level=0.45)
        # Estimates may exceed the mix: drums are what is left and here they pass full scale.
        stems['bass'] = stems['bass'] * -1.9
        mix = np.clip(stems['drums'] * 0 + 0.9 * np.sign(np.sin(np.arange(44100) / 90.0))[:, None], -0.999, 0.999)
        result, output = self.render(stems, mix, gains=(1.0, 1.0, 1 / 1.2))
        self.assertLess(result['gain'], 1)
        total = sum(self.decode(output).values())
        error = total - mix * result['gain']
        self.assertGreater(10 * np.log10(np.sum(mix ** 2) / np.sum(error ** 2)), 15)

    def test_refuses_unusable_input_and_leaves_nothing_behind(self):
        stems, mix = self.parts(3000)
        good = self.write('mix', mix * 32768)
        other = {role: self.write(role, stems[role] * 32767) for role in ('vocals', 'other', 'bass')}
        cases = [(self.write('mono', mix[:, :1] * 32768, channels=1), 'stereo'),
                 (self.write('rate', mix * 32768, rate=48000), '44100'),
                 (self.write('longer', np.concatenate([mix, mix]) * 32768), 'same frame count'),
                 (self.write('empty', mix[:0]), 'same frame count')]
        for source, message in cases:
            with self.assertRaisesRegex(ValueError, message):
                self.pack.render(source, other['vocals'], 1, other['other'], 1, other['bass'], 1, self.root / 'refused')
            self.assertFalse((self.root / 'refused').exists())
        for gain in (0, -1, float('nan')):
            with self.assertRaisesRegex(ValueError, 'gains'):
                self.pack.render(good, other['vocals'], gain, other['other'], 1, other['bass'], 1, self.root / 'refused')
        cut = self.root / 'cut.wav'
        cut.write_bytes(other['bass'].read_bytes()[:-400])
        with self.assertRaises(ValueError):
            self.pack.render(good, other['vocals'], 1, other['other'], 1, cut, 1, self.root / 'refused')
        self.assertFalse((self.root / 'refused').exists())

    def test_the_check_catches_a_shifted_stem(self):
        stems, mix = self.parts(44100)
        encode = self.pack.encode
        def shifted(sources, frames, output, gain, quality):
            encode(sources, frames, output, gain, quality)
            import soundfile as sf
            path = str(output / 'other.ogg')
            audio, rate = sf.read(path, dtype='float32')
            sf.write(path, np.roll(audio, 30, axis=0), rate, format='OGG', subtype='VORBIS')
        with patch.object(self.pack, 'encode', shifted):
            with self.assertRaisesRegex(ValueError, 'add up'):
                self.render(stems, mix)
        self.assertFalse((self.root / 'out').exists())


if __name__ == '__main__':
    unittest.main()
