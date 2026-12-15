import hashlib
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from builder import dj_profile, managed_usb as usb, usb_settings as settings
from builder.jobs import Job

SCHEMA = Path(__file__).parent / 'fixtures/settings-schema.json'


class QuietJob(Job):
    def progress(self, *args):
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
        (game_dir / 'game.json').write_text(json.dumps({'format': 'xz-game/1', 'files': {'doom1.wad': 'unused'}}))
        (self.volume / 'VJTOOLS/games-enabled').write_bytes(b'1\n')

        stems = self.volume / 'CDJMODS/stems/track01'
        stems.mkdir(parents=True, exist_ok=True)
        (stems / 'drums.bin').write_bytes(b'OVPGZ001stems')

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
        self.assertTrue((self.volume / 'CDJMODS/stems/track01/drums.bin').is_file())
        self._assert_music_preserved()

    def test_opt_in_removes_settings_games_stems_while_preserving_music_and_custom_files(self):
        plan = usb.preview_uninstall_usb(self.volume, include_settings=True, include_games=True, include_stems=True)
        paths = {item['path'] for item in plan['files']}
        self.assertIn(usb.SETTINGS, paths)
        self.assertIn('VJ.Tools/Branding/profile.json', paths)
        self.assertIn('VJTOOLS/Games/Doom/doom1.wad', paths)
        self.assertIn('VJTOOLS/games-enabled', paths)
        self.assertIn('CDJMODS/stems/track01/drums.bin', paths)

        usb.uninstall_usb(
            self.volume, plan['identity'], plan, self.job,
            include_settings=True, include_games=True, include_stems=True,
        )
        self.assertFalse((self.volume / 'autoexec.bin').exists())
        self.assertFalse((self.volume / usb.SETTINGS).exists())
        self.assertFalse((self.volume / 'VJ.Tools/Branding').exists())
        self.assertFalse((self.volume / 'VJTOOLS').exists())
        self.assertFalse((self.volume / 'CDJMODS').exists())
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
