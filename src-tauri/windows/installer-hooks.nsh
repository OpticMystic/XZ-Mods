; Tauri includes this file before its own version keys and writes no CompanyName for the installer.
; Keep it equal to bundle.publisher in tauri.conf.json.
VIAddVersionKey "CompanyName" "OpticMystic"

!macro NSIS_HOOK_PREINSTALL
  Push $R0
  Push $R1
  Push $R2
  IfFileExists "$INSTDIR\resources\*.*" 0 xz_resources_done
  IfFileExists "$INSTDIR\resources\runtime\manifest.json" 0 xz_resources_unknown
  GetFullPathName $R0 "$INSTDIR\resources"
  StrCmp $R0 "" xz_resources_failed
  ClearErrors
  CreateDirectory "$INSTDIR\resource-backups"
  IfErrors xz_resources_failed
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
      ClearErrors
      FindFirst $R0 $R1 "$INSTDIR\resource-backups\resources-*"
      IfErrors xz_postun_find_end
xz_postun_loop:
      StrCmp $R1 "" xz_postun_find_end
      StrCmp $R1 "." xz_postun_next
      StrCmp $R1 ".." xz_postun_next
      IfFileExists "$INSTDIR\resource-backups\$R1\runtime\manifest.json" 0 xz_postun_next
        RMDir /r "$INSTDIR\resource-backups\$R1"
xz_postun_next:
      ClearErrors
      FindNext $R0 $R1
      IfErrors xz_postun_find_end xz_postun_loop
xz_postun_find_end:
      StrCmp $R0 "" +2
        FindClose $R0
      Pop $R1
      Pop $R0
      RMDir "$INSTDIR\resource-backups"
      RMDir "$INSTDIR"
  ${EndIf}
xz_postun_done:
!macroend
