@echo off
rem Builds VirtualPads.exe: one file that needs the .NET 9 desktop runtime and the ViGEmBus driver to run.
rem Needs the .NET 9 SDK. Close a running VirtualPads.exe first, otherwise the file cannot be replaced.
rem Keep this file ASCII-only: cmd misparses UTF-8 batch files.
setlocal

rem where the finished program goes
set "OUT=%~dp0..\..\dist"

where dotnet >nul 2>&1
if errorlevel 1 (
    echo The .NET SDK was not found
    exit /b 1
)
dotnet publish "%~dp0VirtualPads.csproj" -c Release -o "%OUT%" --nologo -v quiet || exit /b 1
echo OK: %OUT%\VirtualPads.exe
