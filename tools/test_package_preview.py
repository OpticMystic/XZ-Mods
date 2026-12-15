"""Exercise an isolated portable build with Tauri's real resource mapping."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]


class PortableTranslations(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.app = Path(temporary.name) / 'app'
        self.output = self.app.parent / 'release'
        self.config = json.loads((ROOT / 'src-tauri/tauri.conf.json').read_text(encoding='utf-8'))
        self.files = {src: dst for src, dst in self.config['bundle']['resources'].items()
                      if dst.startswith('resources/translation/')}
        self.assertIn('resources/translation/source.json', self.files.values())
        self.assertIn('resources/translation/tools/xz_translate.py', self.files.values())
        for name in ('docs/intro.md', 'README.md', 'BUILDING.md', 'CHANGELOG.md', 'LICENSE',
                     'release-notes.json', 'release-source.json', '.gitignore', 'source/xdj-xz-toolkit/LICENSE',
                     'resources/runtime/manifest.json', 'src-tauri/target/debug/xz-mods-builder.exe'):
            path = self.app / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('{}', encoding='utf-8')
        for src in self.files:
            original = (self.app / 'src-tauri' / src).resolve()
            self.assertTrue(original.is_relative_to(self.app.resolve()))
            original.parent.mkdir(parents=True, exist_ok=True)
            original.write_bytes(src.encode())
        shutil.copyfile(ROOT / 'tools/package_preview.py', self.app / 'tools/package_preview.py')

    def package(self):
        (self.app / 'src-tauri/tauri.conf.json').write_text(json.dumps(self.config), encoding='utf-8')
        return subprocess.run([sys.executable, self.app / 'tools/package_preview.py', '--output', self.output],
                              cwd=self.app.parent, capture_output=True, text=True)

    def test_translations_present_and_hashed(self):
        result = self.package()
        self.assertEqual(result.returncode, 0, result.stderr)
        archives = json.loads(result.stdout)
        with ZipFile(archives['portable']) as portable, ZipFile(archives['source']) as source:
            root = 'XZ Mods Builder/'
            manifest = json.loads(portable.read(root + 'release-manifest.json'))
            for src, dst in self.files.items():
                self.assertEqual(portable.read(root + dst), src.encode())
                self.assertEqual(manifest['files'][dst], hashlib.sha256(src.encode()).hexdigest())
                path = (self.app / 'src-tauri' / src).resolve().relative_to(self.app.resolve())
                self.assertEqual(source.read('XZ-Mods/' + path.as_posix()), src.encode())

    def test_translation_cannot_escape_bundle(self):
        self.config['bundle']['resources']['../localization/source.json'] = 'resources/translation/../../../escaped.json'
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Translation resource outside its package directory', result.stderr)
        self.assertFalse((self.output / 'escaped.json').exists())
