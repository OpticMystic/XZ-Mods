"""Exercise the packaged macOS uninstaller using a private Applications folder and home."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile


def verify():
    source = Path(__file__).with_name('uninstall_macos.command').read_bytes()
    assert b'\r' not in source and source.startswith(b'#!/bin/sh\n')
    shell = shutil.which('sh') or r'C:\Program Files\Git\bin\sh.exe'
    script = source.decode()
    assert script.count('/Applications/XZ Mods.app') == 1
    script = script.replace('/Applications/XZ Mods.app', '$PWD/Applications/XZ Mods.app')
    setup = '''HOME="$PWD/home"
pgrep() { test -f running; }
sudo() { exit 91; }
'''
    if not Path('/usr/libexec/PlistBuddy').is_file():
        # On other platforms, read just the identifier from the fixture plist.
        setup += '''fixture_id() { sed -n 's:.*<string>\\(.*\\)</string>.*:\\1:p' "$3"; }
'''
        script = script.replace('/usr/libexec/PlistBuddy', 'fixture_id')
    with tempfile.TemporaryDirectory(prefix='xz-uninstall-') as tmp:
        root = Path(tmp).resolve()
        app = root / 'Applications/XZ Mods.app'
        settings = root / 'home/Library/Application Support/com.opticmystic.xzmods'
        cache = root / 'home/Library/Caches/com.opticmystic.xzmods'
        music = root / 'home/Music/keep.wav'
        for folder in (settings, cache, music.parent, app / 'Contents'):
            folder.mkdir(parents=True)
        music.write_bytes(b'music')
        script_path = root / 'test.command'
        script_path.write_bytes((setup + script).encode())

        def run(*args, answers='', fail=False):
            result = subprocess.run([shell, './test.command', *args], cwd=root, input=answers.encode(),
                                    capture_output=True, timeout=15)
            assert result.returncode == int(fail), (result.stdout, result.stderr)
            assert music.read_bytes() == b'music'

        def bundle(identifier):
            (app / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': identifier}))

        run('--yes', fail=True)
        bundle('org.example.unrelated')
        run('--yes', fail=True)
        bundle('com.opticmystic.xzmods')
        (root / 'running').touch()
        run('--yes', fail=True)
        (root / 'running').unlink()
        run(answers='n\ny\n')
        assert app.exists() and settings.exists() and cache.exists()
        run('--yes')
        assert not app.exists() and settings.exists() and cache.exists()
        if os.name != 'nt':
            app.symlink_to(music.parent, target_is_directory=True)
            run('--yes', fail=True)
            app.unlink()
        run(answers='y\n')
        assert not settings.exists() and not cache.exists()
    print('PASS macOS uninstall identity, running app, cancellation, optional app data and music preservation')


if __name__ == '__main__':
    verify()
