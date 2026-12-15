import hashlib
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from builder import dj_profile, managed_usb as usb, usb_settings as settings
from builder.jobs import Job
from builder import games, overcue_writer as writer, overcue_index_v2 as v2, service
from builder.tests.test_overcue_writer import render_roles

SCHEMA = Path(__file__).parent / 'fixtures/settings-schema.json'


class QuietJob(Job):
    def progress(self, *args, **details):
        self.check()


class UninstallUsbTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()
        self.volume = self.root / 'usb'
        self.volume.mkdir()
        self.resources = self.root / 'resources'
        runtime = self.resources / 'runtime'
        runtime.mkdir(parents=True)
        data = SCHEMA.read_bytes()
        (runtime / 'settings-schema.json').write_bytes(data)
        (runtime / 'manifest.json').write_text(json.dumps({
            'runtime_sha256': 'a' * 64,
            'settings_schema_sha256': hashlib.sha256(data).hexdigest(),
        }))
        self.schema = settings.contract(self.resources)
        self.values = settings.defaults(self.schema)
        self.firmware = self.root / 'firmware'
        self.firmware.write_bytes(b'fixture')
        self.job = QuietJob()

        # Populate loader + update backup + settings + branding card + games + stems.
        (self.volume / 'autoexec.bin').write_bytes(b'old loader')
        cfg = self.volume / usb.SETTINGS
        cfg.parent.mkdir(parents=True, exist_ok=True)
        cfg.write_bytes(settings.serialize(self.values, self.schema))

        snap = usb.inspect(self.volume, self.resources)
        with patch.object(usb.usb, 'build_usb', self._build):
            usb.update_loader(self.volume, snap['identity'], snap['loader'], self.firmware, self.firmware, self.resources, self.job)

        branding = self.volume / 'VJ.Tools/Branding'
        branding.mkdir(parents=True, exist_ok=True)
        (branding / 'profile.json').write_text(json.dumps({'schema': dj_profile.OLD_PROFILE_SCHEMA, 'dj_name': 'Tester'}))
        (branding / 'logo.png').write_bytes(b'\x89PNG\r\n\x1a\nfake')

        game_dir = self.volume / 'VJTOOLS/Games/Doom'
        game_dir.mkdir(parents=True, exist_ok=True)
        (game_dir / 'doom1.wad').write_bytes(b'IWADfake')
        wad_sha = hashlib.sha256(b'IWADfake').hexdigest()
        catalog = patch.dict(games.CATALOG['doom'], sha256=wad_sha)
        catalog.start()
        self.addCleanup(catalog.stop)
        (game_dir / 'game.json').write_text(json.dumps({'format': 'xz-game/1', 'game': 'doom', 'wad': 'doom1.wad',
                                                         'files': {'doom1.wad': wad_sha}}))
        (self.volume / 'VJTOOLS/games-enabled').write_bytes(b'1\n')

        render_roles(self.root / 'roles', 64)
        receipt = writer.publish(self.volume, '/Contents/track.wav', 12, hashlib.sha256(b'music data').hexdigest(),
                                 'wav', self.root / 'roles', 'test', 'test', self.job)
        self.mods = self.volume / 'CDJMODS'
        self.bundle = self.mods / 'stems' / receipt['bundle']
        self.drums = self.bundle / writer.role_file('drums')

        # Music, rekordbox library, DJPROFILE/, and unrelated files that MUST remain untouched.
        (self.volume / 'Contents').mkdir(parents=True, exist_ok=True)
        (self.volume / 'Contents/track.wav').write_bytes(b'music data')
        (self.volume / 'PIONEER/rekordbox').mkdir(parents=True, exist_ok=True)
        (self.volume / 'PIONEER/rekordbox/export.pdb').write_bytes(b'rekordbox db')
        (self.volume / 'VJ.Tools/custom-user-note.txt').write_text('keep me')
        (self.volume / 'DJPROFILE').mkdir(parents=True, exist_ok=True)
        (self.volume / 'DJPROFILE/DJPROFILE.json').write_text('{"keep": true}')

    def _build(self, folder, *args):
        path = Path(folder) / 'autoexec.bin'
        path.write_bytes(b'new loader')
        return {'image': str(path)}

    def _assert_music_preserved(self):
        self.assertEqual((self.volume / 'Contents/track.wav').read_bytes(), b'music data')
        self.assertEqual((self.volume / 'PIONEER/rekordbox/export.pdb').read_bytes(), b'rekordbox db')
        self.assertEqual((self.volume / 'VJ.Tools/custom-user-note.txt').read_text(), 'keep me')
        self.assertEqual((self.volume / 'DJPROFILE/DJPROFILE.json').read_text(), '{"keep": true}')

    def test_default_removes_only_loader_and_updates_keeps_settings_games_stems_music(self):
        plan = usb.preview_uninstall_usb(self.volume)
        paths = {item['path'] for item in plan['files']}
        self.assertIn('autoexec.bin', paths)
        self.assertTrue(any(p.startswith('VJ.Tools/XZ-Mods-updates/') for p in paths))
        self.assertNotIn(usb.SETTINGS, paths)
        self.assertFalse(any(p.startswith('VJTOOLS/') for p in paths))
        self.assertFalse(any(p.startswith('CDJMODS/') for p in paths))

        res = usb.uninstall_usb(self.volume, plan['identity'], plan, self.job)
        self.assertTrue(res['music_preserved'])
        self.assertFalse((self.volume / 'autoexec.bin').exists())
        self.assertFalse((self.volume / usb.TRANSACTIONS).exists())
        self.assertTrue((self.volume / usb.SETTINGS).is_file())
        self.assertTrue((self.volume / 'VJTOOLS/Games/Doom/doom1.wad').is_file())
        self.assertTrue((self.drums).is_file())
        self._assert_music_preserved()

    def test_opt_in_removes_settings_games_stems_while_preserving_music_and_custom_files(self):
        plan = usb.preview_uninstall_usb(self.volume, include_settings=True, include_games=True, include_stems=True)
        paths = {item['path'] for item in plan['files']}
        self.assertIn(usb.SETTINGS, paths)
        self.assertNotIn('VJ.Tools/Branding/profile.json', paths)
        self.assertIn('VJTOOLS/Games/Doom/doom1.wad', paths)
        self.assertIn('VJTOOLS/games-enabled', paths)
        self.assertIn(self.drums.relative_to(self.volume).as_posix(), paths)

        usb.uninstall_usb(
            self.volume, plan['identity'], plan, self.job,
            include_settings=True, include_games=True, include_stems=True,
        )
        self.assertFalse((self.volume / 'autoexec.bin').exists())
        self.assertFalse((self.volume / usb.SETTINGS).exists())
        self.assertTrue((self.volume / 'VJ.Tools/Branding/logo.png').is_file())
        self.assertFalse((self.volume / 'VJTOOLS').exists())
        self.assertEqual({p.name for p in self.mods.iterdir()}, {'.xz-mods.lock'})
        self._assert_music_preserved()

    def test_unverified_loader_and_changed_backup_survive(self):
        backup = next((self.volume / usb.TRANSACTIONS).glob('*/previous.bin'))
        backup.write_bytes(b'not the file in the receipt')
        loader = self.volume / 'autoexec.bin'
        loader.write_bytes(b'other firmware loader')
        plan = usb.preview_uninstall_usb(self.volume)
        self.assertTrue(plan['loader_preserved'])
        self.assertEqual(plan['files'], [])
        usb.uninstall_usb(self.volume, plan['identity'], plan, self.job)
        self.assertEqual(loader.read_bytes(), b'other firmware loader')
        self.assertTrue(backup.exists() and (backup.parent / 'receipt.json').exists())

    def test_no_user_paths_from_manifests_and_no_replaced_files(self):
        game = self.volume / 'VJTOOLS/Games/Doom'
        saved = game / 'my-save.bin'
        saved.write_bytes(b'keep')
        card = game / 'game.json'
        data = json.loads(card.read_bytes())
        data['files'][saved.name] = hashlib.sha256(saved.read_bytes()).hexdigest()
        card.write_text(json.dumps(data))
        (game / 'doom1.wad').write_bytes(b'my replacement')
        for path in (self.mods / 'stems' / 'song.wav', self.bundle / 'manual.wav',
                     self.volume / usb.SETTINGS):
            path.write_bytes(b'keep')
        foreign = self.mods / 'stems' / ('f' * 16)
        foreign.mkdir()
        (foreign / 'overcue-manifest.json').write_text('{"writer":{"name":"Other"}}')
        (foreign / self.drums.name).write_bytes(self.drums.read_bytes())
        flags = dict(include_games=True, include_stems=True, include_settings=True)
        plan = usb.preview_uninstall_usb(self.volume, **flags)
        usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, **flags)
        self.assertFalse(self.drums.exists())
        for path in (saved, game / 'doom1.wad', self.mods / 'stems' / 'song.wav', self.bundle / 'manual.wav',
                     self.volume / usb.SETTINGS, foreign / self.drums.name):
            self.assertTrue(path.is_file(), path)
        self._assert_music_preserved()

    def test_mixed_stem_indexes_keep_foreign_rows_and_metadata(self):
        index = writer.read_index(self.mods)[0]
        index['extra'] = {'note': 'keep'}
        index['tracks_onelibrary']['23'] = dict(index['tracks']['12'], bundle='f' * 16)
        (self.mods / 'index.json').write_text(json.dumps(index))
        (self.mods / 'index-v2').mkdir()
        v2.mark_pending(self.mods)
        v2.publish(self.mods, v2.prepare(index))
        plan = usb.preview_uninstall_usb(self.volume, include_stems=True)
        self.assertEqual(plan['index_update']['entries'], 1)
        self.assertTrue(plan['index_update']['v2'])
        usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, include_stems=True)
        index['tracks'] = {}
        self.assertEqual(writer.read_index(self.mods)[0], index)
        self.assertEqual(set(v2.read(self.mods / 'index-v2')), {(2, 23)})
        self.assertFalse((self.mods / 'index-v2-pending').exists())

    def test_interrupted_loader_removal_can_be_finished(self):
        plan = usb.preview_uninstall_usb(self.volume)
        backup = next((self.volume / usb.TRANSACTIONS).glob('*/previous.bin'))
        def stop_at_receipt(*args, **details):
            if not backup.exists():
                raise RuntimeError('test cancellation')
        with patch.object(self.job, 'progress', side_effect=stop_at_receipt):
            with self.assertRaisesRegex(RuntimeError, 'test cancellation'):
                usb.uninstall_usb(self.volume, plan['identity'], plan, self.job)
        self.assertFalse((self.volume / 'autoexec.bin').exists())
        retry = usb.preview_uninstall_usb(self.volume)
        self.assertEqual([f['path'] for f in retry['files']], [(backup.parent / 'receipt.json').relative_to(self.volume).as_posix()])
        usb.uninstall_usb(self.volume, retry['identity'], retry, self.job)
        self.assertFalse((self.volume / usb.TRANSACTIONS).exists())
        self._assert_music_preserved()

    def test_index_write_failure_leaves_every_stem_and_allows_retry(self):
        (self.mods / 'index-v2').mkdir()
        before = (self.mods / 'index.json').read_bytes()
        v2.mark_pending(self.mods)
        v2.publish(self.mods, v2.prepare(json.loads(before)))
        plan = usb.preview_uninstall_usb(self.volume, include_stems=True)
        with patch.object(v2, 'publish', side_effect=OSError('could not publish')):
            with self.assertRaisesRegex(OSError, 'could not publish'):
                usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, include_stems=True)
        self.assertEqual((self.mods / 'index.json').read_bytes(), before)
        self.assertTrue(self.drums.exists() and (self.volume / 'autoexec.bin').exists())
        self.assertEqual(usb.preview_uninstall_usb(self.volume, include_stems=True), plan)
        usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, include_stems=True)
        self.assertFalse(self.drums.exists())
        self._assert_music_preserved()

    def test_interrupted_writer_and_unknown_index_key_are_preserved(self):
        pending = self.mods / 'index-v2-pending'
        pending.write_bytes(b'working')
        with self.assertRaisesRegex(ValueError, 'unfinished'):
            usb.preview_uninstall_usb(self.volume, include_stems=True)
        self.assertEqual(pending.read_bytes(), b'working')
        pending.unlink()
        index = writer.read_index(self.mods)[0]
        index['keyed_by'] = 'something else'
        (self.mods / 'index.json').write_text(json.dumps(index))
        with self.assertRaisesRegex(ValueError, 'unknown library key'):
            usb.preview_uninstall_usb(self.volume, include_stems=True)
        self.assertTrue(self.drums.exists())
        self._assert_music_preserved()

    def test_changed_stem_index_cancels_before_removal(self):
        plan = usb.preview_uninstall_usb(self.volume, include_stems=True)
        with (self.mods / 'index.json').open('ab') as index:
            index.write(b' ')
        with self.assertRaisesRegex(ValueError, 'changed'):
            usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, include_stems=True)
        self.assertTrue(self.drums.exists() and (self.volume / 'autoexec.bin').exists())

    def test_compact_service_confirmation_is_bound_to_preview(self):
        request = dict(volume=str(self.volume), include_stems=True, include_settings=False, include_games=False)
        plan = service.dispatch(dict(request, method='preview_uninstall_usb'), self.job)
        self.assertTrue(all(set(f)=={'path'} for f in plan['files']))
        token = {k:plan[k] for k in ('format','plan_sha256','include_settings','include_games','include_stems')}
        confirm = dict(request, method='uninstall_usb', expected_plan=token, expected_identity=plan['identity'])
        self.assertLess(len(json.dumps(confirm)), 4096)
        with self.assertRaisesRegex(ValueError, 'changed'):
            service.dispatch(dict(confirm, expected_plan=dict(token, plan_sha256='f' * 64)), self.job)
        with patch.object(service, 'resources', return_value=self.resources):
            result = service.dispatch(confirm, self.job)
        self.assertEqual(result['removed_count'], len(plan['files']))
        self.assertNotIn('removed_files', result)
        self.assertFalse(self.drums.exists())
        self._assert_music_preserved()

    def test_rejects_identity_change_plan_mismatch_and_symlinks(self):
        plan = usb.preview_uninstall_usb(self.volume, include_settings=True)
        with self.assertRaisesRegex(ValueError, 'USB changed'):
            usb.uninstall_usb(self.volume, {**plan['identity'], 'directory': 'wrong'}, plan, self.job, include_settings=True)

        # File modified after preview must abort before deleting anything.
        (self.volume / 'autoexec.bin').write_bytes(b'tampered loader')
        with self.assertRaisesRegex(ValueError, 'changed'):
            usb.uninstall_usb(self.volume, plan['identity'], plan, self.job, include_settings=True)
        self.assertTrue((self.volume / usb.SETTINGS).is_file())

        # Option mismatch must be rejected.
        fresh = usb.preview_uninstall_usb(self.volume, include_settings=False)
        with self.assertRaisesRegex(ValueError, 'options'):
            usb.uninstall_usb(self.volume, fresh['identity'], fresh, self.job, include_settings=True)

        # Reject symlink escape inside CDJMODS/stems if present (skipped if OS denies unprivileged symlinks).
        outside = self.root / 'outside.txt'
        outside.write_text('do not delete')
        link = self.volume / 'CDJMODS/stems/escape.txt'
        try:
            os.symlink(outside, link)
        except OSError:
            pass
        else:
            with self.assertRaises(ValueError):
                usb.preview_uninstall_usb(self.volume, include_stems=True)
            self.assertEqual(outside.read_text(), 'do not delete')


if __name__ == '__main__':
    unittest.main(verbosity=2)
