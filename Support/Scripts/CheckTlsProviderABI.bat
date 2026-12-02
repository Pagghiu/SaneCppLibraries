@echo off
setlocal enabledelayedexpansion enableextensions

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..") do set "REPO_ROOT=%%~fI"
set "TEST_FILE=%REPO_ROOT%\Support\CompileTests\TlsProviderABIProbe.cpp"

if not defined VSCMD_VER (
    set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if not exist "!VSWHERE!" (
        echo Error: Visual Studio Locator not found.
        exit /b 1
    )
    set "VCVARSALL="
    for /f "usebackq delims=" %%I in (`"!VSWHERE!" -latest -products * -property installationPath`) do (
        set "VCVARSALL=%%I\VC\Auxiliary\Build\vcvarsall.bat"
    )
    if not exist "!VCVARSALL!" (
        echo Error: vcvarsall.bat not found.
        exit /b 1
    )
    set __VSCMD_ARG_NO_LOGO=1
    set VSCMD_SKIP_SENDTELEMETRY=1
    call "!VCVARSALL!" x86_amd64 || exit /b 1
)

cl.exe /nologo /std:c++14 /Zs /W4 /WX "%TEST_FILE%" || exit /b 1
echo TLS provider ABI probe passed.
