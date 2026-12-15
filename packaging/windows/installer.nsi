; Optional Windows installer for Mandelbrot Explorer (NSIS 3).
;
; Built by tools/build_windows_installer.ps1 after a staged Windows package
; exists. Defaults to a per-user install under %LOCALAPPDATA%\Programs so the
; unsigned installer never needs an administrator prompt.

Unicode true

!ifndef VERSION
    !define VERSION "0.0.0"
!endif
!ifndef VERSION_NUMERIC
    !define VERSION_NUMERIC "0.0.0.0"
!endif
!ifndef STAGE_DIR
    !error "STAGE_DIR must be defined (staged Windows package directory)"
!endif
!ifndef OUTFILE
    !error "OUTFILE must be defined (installer output path)"
!endif
!ifndef STAGE_SIZE_KB
    !define STAGE_SIZE_KB 0
!endif

!define APP_NAME "Mandelbrot Explorer"
!define APP_KEY "Software\MandelbrotExplorer"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\MandelbrotExplorer"
!define GUI_EXE "$INSTDIR\bin\MandelbrotExplorer.exe"
!define START_MENU_DIR "$SMPROGRAMS\Mandelbrot Explorer"
!define GUI_SHORTCUT "$SMPROGRAMS\Mandelbrot Explorer\Mandelbrot Explorer.lnk"
!define DESKTOP_SHORTCUT "$DESKTOP\Mandelbrot Explorer.lnk"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

Name "${APP_NAME} ${VERSION}"
Caption "${APP_NAME} ${VERSION} Setup"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\MandelbrotExplorer"
InstallDirRegKey HKCU "${APP_KEY}" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUninstDetails show
BrandingText "${APP_NAME} ${VERSION}"

!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_FINISHPAGE_RUN "${GUI_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(LaunchApp)"
!define MUI_FINISHPAGE_LINK "Project homepage"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/underorangetree/MandelbrotExplorer"
!define MUI_LANGDLL_REGISTRY_ROOT "HKCU"
!define MUI_LANGDLL_REGISTRY_KEY "${APP_KEY}"
!define MUI_LANGDLL_REGISTRY_VALUENAME "InstallerLanguage"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${STAGE_DIR}\LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_RESERVEFILE_LANGDLL

VIProductVersion "${VERSION_NUMERIC}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "CompanyName" "underorangetree"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileDescription" "${APP_NAME} ${VERSION} Setup"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "LegalCopyright" "Copyright (c) underorangetree"

LangString LaunchApp ${LANG_ENGLISH} "Launch Mandelbrot Explorer"
LangString LaunchApp ${LANG_SIMPCHINESE} "启动 Mandelbrot Explorer"
LangString SecMainName ${LANG_ENGLISH} "Mandelbrot Explorer (required)"
LangString SecMainName ${LANG_SIMPCHINESE} "Mandelbrot Explorer（必需）"
LangString SecDesktopName ${LANG_ENGLISH} "Desktop shortcut"
LangString SecDesktopName ${LANG_SIMPCHINESE} "桌面快捷方式"
LangString SecDevName ${LANG_ENGLISH} "C ABI development files"
LangString SecDevName ${LANG_SIMPCHINESE} "C ABI 开发文件"
LangString SecMainDesc ${LANG_ENGLISH} "Installs MandelbrotExplorerCLI.exe, the MandelbrotExplorer.exe GUI, runtime DLLs, documentation and a Start Menu shortcut."
LangString SecMainDesc ${LANG_SIMPCHINESE} "安装 MandelbrotExplorerCLI.exe、MandelbrotExplorer.exe 图形界面、运行时 DLL、文档和开始菜单快捷方式。"
LangString SecDesktopDesc ${LANG_ENGLISH} "Create a desktop shortcut for Mandelbrot Explorer."
LangString SecDesktopDesc ${LANG_SIMPCHINESE} "为 Mandelbrot Explorer 创建桌面快捷方式。"
LangString SecDevDesc ${LANG_ENGLISH} "Install C ABI headers, import libraries and the CMake package for developers."
LangString SecDevDesc ${LANG_SIMPCHINESE} "为开发者安装 C ABI 头文件、导入库和 CMake 包。"
LangString AppShortcutDesc ${LANG_ENGLISH} "Mandelbrot Explorer GUI"
LangString AppShortcutDesc ${LANG_SIMPCHINESE} "Mandelbrot Explorer 图形界面"
LangString Need64Bit ${LANG_ENGLISH} "This installer requires 64-bit Windows."
LangString Need64Bit ${LANG_SIMPCHINESE} "此安装程序需要 64 位 Windows。"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP|MB_OK "$(Need64Bit)"
        Abort
    ${EndIf}
    SetRegView 64
    IfSilent initDone
    !insertmacro MUI_LANGDLL_DISPLAY
initDone:
FunctionEnd

Function un.onInit
    SetRegView 64
    !insertmacro MUI_UNGETLANGUAGE
FunctionEnd

Section "$(SecMainName)" SecMain
    SectionIn RO
    SetShellVarContext current
    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\LICENSE"
    File "${STAGE_DIR}\README.md"
    File "${STAGE_DIR}\CHANGELOG.md"
    File "${STAGE_DIR}\THIRD_PARTY_NOTICES.txt"
    File "${STAGE_DIR}\RUNNING.txt"
    SetOutPath "$INSTDIR\docs"
    File /r "${STAGE_DIR}\docs\*"
    SetOutPath "$INSTDIR\bin"
    File /r "${STAGE_DIR}\bin\*"

    SetOutPath "$INSTDIR"
    CreateDirectory "${START_MENU_DIR}"
    Delete "$SMPROGRAMS\Mandelbrot Explorer\Mandelbrot Explorer Preview.lnk"
    Delete "$DESKTOP\Mandelbrot Explorer Preview.lnk"
    CreateShortCut "${GUI_SHORTCUT}" "${GUI_EXE}" "" "${GUI_EXE}" 0 \
        SW_SHOWNORMAL "" "$(AppShortcutDesc)"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    WriteRegStr HKCU "${APP_KEY}" "InstallDir" "$INSTDIR"
    WriteRegStr HKCU "${APP_KEY}" "Version" "${VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${APP_NAME} ${VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "underorangetree"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "https://github.com/underorangetree/MandelbrotExplorer"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "HelpLink" "https://github.com/underorangetree/MandelbrotExplorer"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "${GUI_EXE},0"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "EstimatedSize" ${STAGE_SIZE_KB}
SectionEnd

Section /o "$(SecDesktopName)" SecDesktop
    SetShellVarContext current
    CreateShortCut "${DESKTOP_SHORTCUT}" "${GUI_EXE}" "" "${GUI_EXE}" 0 \
        SW_SHOWNORMAL "" "$(AppShortcutDesc)"
SectionEnd

Section /o "$(SecDevName)" SecDev
    SetShellVarContext current
    SetOutPath "$INSTDIR\include"
    File /r "${STAGE_DIR}\include\*"
    SetOutPath "$INSTDIR\lib"
    File /r "${STAGE_DIR}\lib\*"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "$(SecMainDesc)"
    !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "$(SecDesktopDesc)"
    !insertmacro MUI_DESCRIPTION_TEXT ${SecDev} "$(SecDevDesc)"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
    SetShellVarContext current
    Delete "${GUI_SHORTCUT}"
    Delete "$SMPROGRAMS\Mandelbrot Explorer\Mandelbrot Explorer Preview.lnk"
    RMDir "${START_MENU_DIR}"
    Delete "${DESKTOP_SHORTCUT}"
    Delete "$DESKTOP\Mandelbrot Explorer Preview.lnk"

    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    DeleteRegKey HKCU "${APP_KEY}"

    ; Remove only the paths this installer creates so a custom install
    ; directory shared with other files is not wiped recursively.
    RMDir /r "$INSTDIR\bin"
    RMDir /r "$INSTDIR\docs"
    RMDir /r "$INSTDIR\include"
    RMDir /r "$INSTDIR\lib"
    Delete "$INSTDIR\LICENSE"
    Delete "$INSTDIR\README.md"
    Delete "$INSTDIR\CHANGELOG.md"
    Delete "$INSTDIR\THIRD_PARTY_NOTICES.txt"
    Delete "$INSTDIR\RUNNING.txt"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
SectionEnd
