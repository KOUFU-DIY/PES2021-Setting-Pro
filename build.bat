@echo off
rem Builds dist\PES2021SettingsPro.exe (x64, static CRT, needs no runtime).
rem Keep this file ASCII-only: cmd misparses UTF-8 batch files.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with C++ tools was not found
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1

cd /d "%~dp0"
if not exist build mkdir build
if not exist dist mkdir dist
rc /nologo /fo build\app.res src\app.rc || exit /b 1
cl /nologo /std:c++17 /O1 /MT /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\ /Fe:dist\PES2021SettingsPro.exe src\*.cpp build\app.res /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /PDB:build\PES2021SettingsPro.pdb user32.lib gdi32.lib comctl32.lib shell32.lib ole32.lib advapi32.lib dinput8.lib dxguid.lib cfgmgr32.lib gdiplus.lib dwmapi.lib winhttp.lib dxgi.lib imm32.lib comdlg32.lib hid.lib || exit /b 1
echo OK: %~dp0dist\PES2021SettingsPro.exe
