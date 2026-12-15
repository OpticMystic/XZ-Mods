"""Run the real NSIS resource backup hook on isolated Windows fixtures."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import _winapi

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--makensis', type=Path, default=Path(os.environ.get('LOCALAPPDATA', '.'))/'tauri/NSIS/makensis.exe')
args = parser.parse_args()
hook = Path(__file__).resolve().parents[1]/'src-tauri/windows/installer-hooks.nsh'
def files(root):
    return {p.relative_to(root).as_posix():hashlib.sha256(p.read_bytes()).hexdigest() for p in root.rglob('*') if p.is_file()}
with tempfile.TemporaryDirectory(prefix='xz-resource-backup-') as folder:
    work = Path(folder).resolve()
    install = work/'app with spaces'
    assert install.resolve().is_relative_to(work)
    program = work/'fixture.exe'
    script = work/'fixture.nsi'
    script.write_text(f'''Name "XZ resource backup fixture"
OutFile "{program}"
InstallDir "{install}"
RequestExecutionLevel user
SilentInstall silent
VIProductVersion "0.0.0.0"
SilentUninstall silent
!include "LogicLib.nsh"
!define STARTMENUFOLDER "XZ Mods test"
Var AppStartMenuFolder
Var UpdateMode
!include "{hook}"
Section
  !insertmacro NSIS_HOOK_PREINSTALL
  CreateDirectory "$INSTDIR"
  WriteUninstaller "$INSTDIR\\uninstall.exe"
SectionEnd
Section "Uninstall"
  StrCmp $INSTDIR "{install}" +2
    Abort
  StrCpy $AppStartMenuFolder "{work.name}"
  StrCpy $UpdateMode 0
  IfFileExists "$INSTDIR\\updating" 0 +2
    StrCpy $UpdateMode 1
  !insertmacro NSIS_HOOK_POSTUNINSTALL
SectionEnd
''', encoding='utf-8')
    compile_result = subprocess.run([str(args.makensis),'/V2',str(script)],stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
    assert compile_result.returncode == 0, compile_result.stdout.decode(errors='replace')
    def run():
        return subprocess.run([str(program),'/S'],creationflags=subprocess.CREATE_NO_WINDOW).returncode
    assert run()==0 and not (install/'resource-backups').exists()
    for revision in (1,2):
        resources=install/'resources'
        for name in ('source/toolkit/stale.txt','runtime/manifest.json','runtime/old-helper','mod-version-seeds/catalog.json','inference/__pycache__/old.pyc'):
            path=resources/name
            path.parent.mkdir(parents=True,exist_ok=True)
            path.write_text(str(revision)+name)
        expected=files(resources)
        assert run()==0
        assert not resources.exists()
        assert files(install/f'resource-backups/resources-{revision}')==expected
    first=files(install/'resource-backups/resources-1')
    unknown=install/'resources/unknown.txt'
    unknown.parent.mkdir()
    unknown.write_text('preserve unidentified data')
    assert run()!=0 and unknown.read_text()=='preserve unidentified data'
    assert files(install/'resource-backups/resources-1')==first
    def uninstall():
        return subprocess.run(f'"{install / "uninstall.exe"}" /S _?={install}', creationflags=subprocess.CREATE_NO_WINDOW).returncode
    backups=install/'resource-backups'
    unrelated=work/'unrelated'
    unrelated.mkdir()
    def marker(folder):
        file=folder/'runtime/manifest.json'
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text('keep')
        return file
    keep=[marker(unrelated),marker(backups/'resources-user'),marker(backups/'resources-09')]
    missing=backups/'resources-7'
    missing.mkdir()
    (missing/'my-file').write_text('keep')
    keep.append(missing/'my-file')
    nested=backups/'resources-3'
    marker(nested)
    for junction in (backups/'resources-4',nested/'nested junction'):
        _winapi.CreateJunction(str(unrelated),str(junction))
    (install/'updating').touch()
    assert uninstall()==0
    assert files(backups/'resources-1')==first and files(backups/'resources-2')==expected
    (install/'updating').unlink()
    assert uninstall()==0
    assert all(not (backups/f'resources-{n}').exists() for n in (1,2))
    assert all(p.read_text()=='keep' for p in keep)
    assert unknown.read_text()=='preserve unidentified data'
    assert (nested/'nested junction').is_junction() and (backups/'resources-4').is_junction()
    backups.rename(install/'old-backups')
    marker(unrelated/'resources-1')
    _winapi.CreateJunction(str(unrelated),str(backups))
    assert uninstall()==0
    assert (unrelated/'resources-1/runtime/manifest.json').read_text()=='keep'
    marker(install/'resources')
    assert run()!=0 and unknown.read_text()=='preserve unidentified data'
print('PASS install, repeated backups, update preservation, uninstall, unknown files and junctions')
