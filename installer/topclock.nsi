; Per-user installer: no administrator prompt, nothing to download.
Unicode true
SetCompressor /SOLID lzma
!ifndef VERSION
  !define VERSION "1.0.0"
!endif
!define UNINSTALL "Software\Microsoft\Windows\CurrentVersion\Uninstall\TopClock"
!define RUN "Software\Microsoft\Windows\CurrentVersion\Run"

Name "TopClock"
OutFile "..\build\TopClock-Setup-${VERSION}.exe"
InstallDir "$LOCALAPPDATA\Programs\TopClock"
RequestExecutionLevel user
Icon "..\res\topclock.ico"
UninstallIcon "..\res\topclock.ico"

Page instfiles
UninstPage uninstConfirm
UninstPage instfiles
AutoCloseWindow true

Section
  ; close a running copy so its file can be replaced
  IfFileExists "$INSTDIR\TopClock.exe" 0 +3
    ExecWait '"$INSTDIR\TopClock.exe" --quit'
    Sleep 500
  SetOutPath "$INSTDIR"
  File "..\build\TopClock.exe"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\TopClock.lnk" "$INSTDIR\TopClock.exe"
  WriteRegStr HKCU "${RUN}" "TopClock" '"$INSTDIR\TopClock.exe"'
  WriteRegStr HKCU "${UNINSTALL}" "DisplayName" "TopClock"
  WriteRegStr HKCU "${UNINSTALL}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTALL}" "DisplayIcon" "$INSTDIR\TopClock.exe"
  WriteRegStr HKCU "${UNINSTALL}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKCU "${UNINSTALL}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL}" "NoRepair" 1
  Exec '"$INSTDIR\TopClock.exe"'
SectionEnd

Section "Uninstall"
  ExecWait '"$INSTDIR\TopClock.exe" --quit'
  Sleep 500
  Delete "$INSTDIR\TopClock.exe"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\TopClock.lnk"
  Delete "$APPDATA\TopClock\settings.ini"
  RMDir "$APPDATA\TopClock"
  DeleteRegValue HKCU "${RUN}" "TopClock"
  DeleteRegKey HKCU "${UNINSTALL}"
SectionEnd
