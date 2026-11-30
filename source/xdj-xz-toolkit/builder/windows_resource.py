# SPDX-License-Identifier: MIT
"""Version resource and application manifest for the desktop helpers built with zig cc on Windows.

Antivirus models score an unlabelled executable without a manifest worse (GitHub #2); the app and the backend
service already carry both. The publisher fields come from the app's tauri.conf.json when the toolkit sits inside
the app, and the version from the backend's VERSION.
"""
import json
from pathlib import Path
import re

TOOLKIT = Path(__file__).resolve().parents[1]
FALLBACK = {'productName': 'XZ Mods', 'publisher': 'OpticMystic', 'copyright': 'Copyright (c) 2026 VJ.Tools. MIT License.'}

MANIFEST = '''<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="OpticMystic.XZMods.{internal}" version="{dotted}" processorArchitecture="*"/>
  <description>{description}</description>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application><supportedOS Id="{{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}}"/></application>
  </compatibility>
</assembly>
'''


def identity():
    config = TOOLKIT.parents[1] / 'src-tauri' / 'tauri.conf.json'
    fields = dict(FALLBACK)
    if config.is_file():
        data = json.loads(config.read_text(encoding='utf-8'))
        fields.update(productName=data['productName'], publisher=data['bundle']['publisher'], copyright=data['bundle']['copyright'])
    version = re.search(r"^VERSION='([^']+)'", (TOOLKIT / 'builder' / 'service.py').read_text(encoding='utf-8'), re.M).group(1)
    return fields, version


def _quoted(text):
    return '"' + text.replace('"', '""') + '"'


def write(folder, output, description):
    """Write <output stem>.rc and its manifest into folder; return the .rc path to pass to zig cc."""
    fields, version = identity()
    numbers = (list(map(int, re.findall(r'\d+', version))) + [0, 0, 0, 0])[:4]
    internal = Path(output).stem
    folder = Path(folder)
    manifest = folder / (internal + '.manifest')
    manifest.write_text(MANIFEST.format(internal=internal, dotted='.'.join(map(str, numbers)), description=description), encoding='utf-8')
    strings = {'CompanyName': fields['publisher'], 'FileDescription': description, 'FileVersion': version,
               'InternalName': internal, 'LegalCopyright': fields['copyright'], 'OriginalFilename': Path(output).name,
               'ProductName': fields['productName'], 'ProductVersion': version}
    rc = folder / (internal + '.rc')
    rc.write_text('\n'.join([
        f'1 24 {_quoted(manifest.name)}',
        '1 VERSIONINFO',
        'FILEVERSION ' + ','.join(map(str, numbers)),
        'PRODUCTVERSION ' + ','.join(map(str, numbers)),
        'FILEFLAGSMASK 0x3f', 'FILEFLAGS 0x0', 'FILEOS 0x40004', 'FILETYPE 0x1', 'FILESUBTYPE 0x0',
        'BEGIN', '  BLOCK "StringFileInfo"', '  BEGIN', '    BLOCK "040904B0"', '    BEGIN',
        *[f'      VALUE {_quoted(key)}, {_quoted(value)}' for key, value in strings.items()],
        '    END', '  END', '  BLOCK "VarFileInfo"', '  BEGIN', '    VALUE "Translation", 0x409, 1200', '  END', 'END', '']),
        encoding='utf-8')
    return rc
