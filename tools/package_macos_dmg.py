"""Make and check the XZ Mods disk image from a signed .app bundle."""
import argparse
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile


def check_bundle(app, command):
    info = plistlib.loads((app / 'Contents/Info.plist').read_bytes())
    if info.get('CFBundleIdentifier') != 'com.opticmystic.xzmods':
        raise ValueError('Unexpected application identifier')
    bundled = app / 'Contents/Resources/resources/uninstall_macos.command'
    for path in (command, bundled):
        if path.is_symlink() or not path.is_file() or not os.access(path, os.X_OK):
            raise ValueError(f'Missing executable uninstaller at {path}')
        if path.read_bytes() != Path(__file__).with_name('uninstall_macos.command').read_bytes():
            raise ValueError(f'Incorrect uninstaller at {path}')
    subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '--strict', app], check=True)


def package(app, output):
    if sys.platform != 'darwin':
        raise SystemExit('Build the disk image on macOS.')
    app = app.resolve(strict=True)
    if app.name != 'XZ Mods.app' or output.suffix != '.dmg' or output.exists() or output.is_symlink():
        raise ValueError('Expected XZ Mods.app and an unused .dmg output path')
    uninstaller = 'Uninstall XZ Mods.command'
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='xz-image-') as tmp:
        stage, mount, image = (Path(tmp) / name for name in ('layout', 'mounted', 'XZ Mods.dmg'))
        stage.mkdir()
        mount.mkdir()
        subprocess.run(['/usr/bin/ditto', app, stage / app.name], check=True)
        (stage / 'Applications').symlink_to('/Applications', target_is_directory=True)
        shutil.copyfile(Path(__file__).with_name('uninstall_macos.command'), stage / uninstaller)
        (stage / uninstaller).chmod(0o755)
        check_bundle(stage / app.name, stage / uninstaller)
        subprocess.run(['/usr/bin/hdiutil', 'create', '-volname', 'XZ Mods', '-srcfolder', stage,
                        '-format', 'UDZO', image], check=True)
        subprocess.run(['/usr/bin/hdiutil', 'attach', '-readonly', '-nobrowse', '-mountpoint', mount,
                        image], check=True)
        try:
            check_bundle(mount / app.name, mount / uninstaller)
            if os.readlink(mount / 'Applications') != '/Applications':
                raise ValueError('Incorrect Applications shortcut')
        finally:
            subprocess.run(['/usr/bin/hdiutil', 'detach', mount], check=True)
        image.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    package(args.app, args.output)
