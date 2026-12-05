; Cry VST3 installer (NSIS 3, Modern UI 2).
;   makensis /DVERSION=1.0.0 /DBUNDLE=path\to\Cry.vst3 installer\cry.nsi
; Installs the bundle to the standard VST3 folder: C:\Program Files\Common Files\VST3\Cry.vst3

Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!ifndef VERSION
  !define VERSION "1.0.0"
!endif
!ifndef BUNDLE
  !define BUNDLE "..\build\VST3\Release\Cry.vst3"
!endif

Name "Cry ${VERSION}"
OutFile "Cry-${VERSION}-Windows-Setup.exe"
InstallDir "$COMMONFILES64\VST3"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
BrandingText "Cry ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Cry"
VIAddVersionKey "FileDescription" "Cry VST3 installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "CompanyName" "R4N-WAV"
VIAddVersionKey "LegalCopyright" "R4N-WAV"

!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Cry"

; ---- look: the rendered Cobalt panel
!define MUI_ICON "cry.ico"
!define MUI_UNICON "cry.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "welcome.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "welcome.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "header.bmp"
!define MUI_ABORTWARNING
!define MUI_BGCOLOR "1E2A4A"
!define MUI_TEXTCOLOR "E8ECF4"

!define MUI_WELCOMEPAGE_TITLE "Cry ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "Cry is a pitch shifter in a small piece of hardware: PITCH (plus or minus 12 semitones), FORMANT (hold or follow) and IN/OUT.$\r$\n$\r$\nThis installs the Cry VST3 plug-in for all users into the standard VST3 folder. Close your DAW before continuing."
!define MUI_DIRECTORYPAGE_TEXT_TOP "Cry.vst3 goes into this VST3 folder. Every VST3 host scans the default location; change it only if you keep plug-ins elsewhere."
!define MUI_FINISHPAGE_TITLE "Cry is installed"
!define MUI_FINISHPAGE_TEXT "Rescan plug-ins in your DAW and look for Cry (by R4N-WAV) under VST3 effects."

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "Cry needs 64-bit Windows."
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section "Cry VST3" SecMain
  SectionIn RO
  ; replace an older copy completely
  RMDir /r "$INSTDIR\Cry.vst3"
  SetOutPath "$INSTDIR"
  File /r "${BUNDLE}"
  ; uninstaller and Apps & features entry
  CreateDirectory "$PROGRAMFILES64\Cry"
  WriteUninstaller "$PROGRAMFILES64\Cry\Uninstall Cry.exe"
  File "/oname=$PROGRAMFILES64\Cry\cry.ico" "cry.ico"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "Cry (VST3)"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "R4N-WAV"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$PROGRAMFILES64\Cry\cry.ico"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR\Cry.vst3"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$PROGRAMFILES64\Cry\Uninstall Cry.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} $0 != ""
    RMDir /r "$0"
  ${Else}
    RMDir /r "$COMMONFILES64\VST3\Cry.vst3"
  ${EndIf}
  DeleteRegKey HKLM "${UNINST_KEY}"
  Delete "$PROGRAMFILES64\Cry\cry.ico"
  Delete "$PROGRAMFILES64\Cry\Uninstall Cry.exe"
  RMDir "$PROGRAMFILES64\Cry"
SectionEnd
