; Tauri includes this file before its own version keys and writes no CompanyName for the installer.
; Keep it equal to bundle.publisher in tauri.conf.json.
VIAddVersionKey "CompanyName" "OpticMystic"

; Only traverse real directories. A junction, symlink or unreadable path must
; never redirect an upgrade or uninstall to a different tree.
!macro XZ_REQUIRE_DIRECTORY path skip
  System::Call 'kernel32::GetFileAttributesW(w "${path}") i .s'
  Pop $R3
  IntOp $R3 $R3 & 0x410
  IntCmp $R3 0x10 +1 ${skip} ${skip}
!macroend

!macro NSIS_HOOK_PREINSTALL
  Push $R0
  Push $R1
  Push $R2
  Push $R3
  IfFileExists "$INSTDIR\resources\*.*" 0 xz_resources_done
  !insertmacro XZ_REQUIRE_DIRECTORY "$INSTDIR\resources" xz_resources_unknown
  !insertmacro XZ_REQUIRE_DIRECTORY "$INSTDIR\resources\runtime" xz_resources_unknown
  IfFileExists "$INSTDIR\resources\runtime\manifest.json" 0 xz_resources_unknown
  GetFullPathName $R0 "$INSTDIR\resources"
  StrCmp $R0 "" xz_resources_failed
  ClearErrors
  CreateDirectory "$INSTDIR\resource-backups"
  IfErrors xz_resources_failed
  !insertmacro XZ_REQUIRE_DIRECTORY "$INSTDIR\resource-backups" xz_resources_failed
  GetFullPathName $R1 "$INSTDIR\resource-backups"
  StrCmp $R1 "" xz_resources_failed
  StrCpy $R2 1
xz_resources_find:
  IfFileExists "$R1\resources-$R2" 0 xz_resources_move
  IntOp $R2 $R2 + 1
  Goto xz_resources_find
xz_resources_move:
  ClearErrors
  Rename "$R0" "$R1\resources-$R2"
  IfErrors xz_resources_failed xz_resources_done
xz_resources_unknown:
  Abort "Existing resource files could not be identified as XZ Mods files. Nothing was removed."
xz_resources_failed:
  Abort "Close XZ Mods and retry. Its previous bundled files could not be backed up."
xz_resources_done:
  Pop $R3
  Pop $R2
  Pop $R1
  Pop $R0
!macroend

!macro NSIS_HOOK_POSTINSTALL
  ${If} $NoShortcutMode <> 1
    !if "${STARTMENUFOLDER}" != ""
      IfFileExists "$INSTDIR\uninstall.exe" 0 xz_postinst_done
        CreateDirectory "$SMPROGRAMS\$AppStartMenuFolder"
        CreateShortCut "$SMPROGRAMS\$AppStartMenuFolder\Uninstall XZ Mods.lnk" "$INSTDIR\uninstall.exe"
    !else
      IfFileExists "$INSTDIR\uninstall.exe" 0 xz_postinst_done
        CreateShortCut "$SMPROGRAMS\Uninstall XZ Mods.lnk" "$INSTDIR\uninstall.exe"
    !endif
  ${EndIf}
xz_postinst_done:
!macroend

; $R2 is a verified backup root. Delete files without following directory
; reparse points at any depth. A skipped child keeps its parent in place.
Function un.XZRemoveBackup
  Push $R0
  Push $R1
  Push $R3
  !insertmacro XZ_REQUIRE_DIRECTORY "$R2" xz_backup_done
  ClearErrors
  FindFirst $R0 $R1 "$R2\*"
  IfErrors xz_backup_done
xz_backup_loop:
  StrCmp $R1 "" xz_backup_end
  StrCmp $R1 "." xz_backup_next
  StrCmp $R1 ".." xz_backup_next
  System::Call 'kernel32::GetFileAttributesW(w "$R2\$R1") i .s'
  Pop $R3
  IntOp $R3 $R3 & 0x410
  StrCmp $R3 0 0 xz_backup_subdir
    Delete "$R2\$R1"
    Goto xz_backup_next
xz_backup_subdir:
  IntCmp $R3 0x10 0 xz_backup_next xz_backup_next
  Push $R2
  StrCpy $R2 "$R2\$R1"
  Call un.XZRemoveBackup
  Pop $R2
xz_backup_next:
  ClearErrors
  FindNext $R0 $R1
  IfErrors xz_backup_end xz_backup_loop
xz_backup_end:
  FindClose $R0
  RMDir "$R2"
xz_backup_done:
  Pop $R3
  Pop $R1
  Pop $R0
FunctionEnd

!macro NSIS_HOOK_POSTUNINSTALL
  ${If} $UpdateMode <> 1
    !if "${STARTMENUFOLDER}" != ""
      Delete "$SMPROGRAMS\$AppStartMenuFolder\Uninstall XZ Mods.lnk"
      RMDir "$SMPROGRAMS\$AppStartMenuFolder"
    !else
      Delete "$SMPROGRAMS\Uninstall XZ Mods.lnk"
    !endif
    IfFileExists "$INSTDIR\resource-backups\*.*" 0 xz_postun_done
      Push $R0
      Push $R1
      Push $R2
      Push $R3
      !insertmacro XZ_REQUIRE_DIRECTORY "$INSTDIR\resource-backups" xz_postun_restore
      ClearErrors
      FindFirst $R0 $R1 "$INSTDIR\resource-backups\resources-*"
      IfErrors xz_postun_restore
xz_postun_loop:
      StrCmp $R1 "" xz_postun_find_end
      StrCpy $R2 $R1 "" 10
      IntOp $R2 $R2 + 0
      IntCmp $R2 0 xz_postun_next xz_postun_next +1
      StrCmp $R1 "resources-$R2" 0 xz_postun_next
      StrCpy $R2 "$INSTDIR\resource-backups\$R1"
      !insertmacro XZ_REQUIRE_DIRECTORY "$R2" xz_postun_next
      !insertmacro XZ_REQUIRE_DIRECTORY "$R2\runtime" xz_postun_next
      IfFileExists "$R2\runtime\manifest.json" 0 xz_postun_next
      System::Call 'kernel32::GetFileAttributesW(w "$R2\runtime\manifest.json") i .s'
      Pop $R3
      IntOp $R3 $R3 & 0x410
      StrCmp $R3 0 0 xz_postun_next
      Call un.XZRemoveBackup
xz_postun_next:
      ClearErrors
      FindNext $R0 $R1
      IfErrors xz_postun_find_end xz_postun_loop
xz_postun_find_end:
      FindClose $R0
      RMDir "$INSTDIR\resource-backups"
      RMDir "$INSTDIR"
xz_postun_restore:
      Pop $R3
      Pop $R2
      Pop $R1
      Pop $R0
  ${EndIf}
xz_postun_done:
!macroend
