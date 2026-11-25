@echo off
setlocal enabledelayedexpansion enableextensions

set "SCRIPT_DIR=%~dp0"
@REM Remove the trailing slash
set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"

@REM CMD cannot use a UNC current directory. pushd assigns one a temporary drive letter.
set "BOOTSTRAP_PUSHED_UNC=0"
if "%SCRIPT_DIR:~0,2%"=="\\" (
    pushd "%SCRIPT_DIR%"
    if !errorlevel! neq 0 (
        echo Failed to map UNC bootstrap directory
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
    set "BOOTSTRAP_PUSHED_UNC=1"
) else (
    cd /d "%SCRIPT_DIR%"
)

set "__VSCMD_ARG_NO_LOGO=1"
set "VSCMD_SKIP_SENDTELEMETRY=1"
set "VCPKG_KEEP_ENV_VARS=VSCMD_SKIP_SENDTELEMETRY"

@REM Reuse an existing developer prompt or discover an instance with the required C++ tools.
if not defined VSCMD_VER (
    set "vswhere_path=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if not exist "!vswhere_path!" (
        echo Error: Visual Studio Locator not found.
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )

    set "vcvars_arch=x86_amd64"
    set "vc_component=Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
    set "windows_arch=%PROCESSOR_ARCHITECTURE%"
    if defined PROCESSOR_ARCHITEW6432 set "windows_arch=%PROCESSOR_ARCHITEW6432%"
    if /i "!windows_arch!"=="ARM64" (
        set "vcvars_arch=arm64"
        set "vc_component=Microsoft.VisualStudio.Component.VC.Tools.ARM64"
    )

    set "vcvarsall_path="
    for /f "usebackq delims=" %%i in (`"!vswhere_path!" -latest -products * -requires !vc_component! -property installationPath`) do (
        set "vcvarsall_path=%%i\VC\Auxiliary\Build\vcvarsall.bat"
    )
    if not exist "!vcvarsall_path!" (
        echo Error: No Visual Studio installation with !vc_component! was found.
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )

    call "!vcvarsall_path!" !vcvars_arch!
    if errorlevel 1 (
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
)

set "BOOTSTRAP_ROOT=%CD%"
set "BOOTSTRAP_ALIAS_ROOT="
if not "%SCRIPT_DIR:~200,1%"=="" (
    set "BOOTSTRAP_ALIAS_ROOT=%TEMP%\SC-bootstrap-root-%RANDOM%-%RANDOM%"
    rmdir "!BOOTSTRAP_ALIAS_ROOT!" 2>nul
    mklink /J "!BOOTSTRAP_ALIAS_ROOT!" "%SCRIPT_DIR%" >nul 2>nul
    if !errorlevel! neq 0 (
        rmdir "!BOOTSTRAP_ALIAS_ROOT!" 2>nul
        mklink /D "!BOOTSTRAP_ALIAS_ROOT!" "%SCRIPT_DIR%" >nul
    )
    if !errorlevel! neq 0 (
        echo Failed to create bootstrap path alias
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
    set "BOOTSTRAP_ROOT=!BOOTSTRAP_ALIAS_ROOT!"
)

set "BOOTSTRAP_DIR=%BOOTSTRAP_ROOT%\_Build\_Tools\Windows"
if /i "%VSCMD_ARG_TGT_ARCH%"=="arm64" set "BOOTSTRAP_DIR=%BOOTSTRAP_DIR%\ARM64"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x86" set "BOOTSTRAP_DIR=%BOOTSTRAP_DIR%\Win32"
set "BOOTSTRAP_EXE=%BOOTSTRAP_DIR%\ToolsBootstrap.exe"

@REM Create platform Tools directory if needed
mkdir "%BOOTSTRAP_DIR%" 2>nul

@REM Check if ToolsBootstrap needs to be built
if not exist "%BOOTSTRAP_EXE%" (
    set build_bootstrap=1
) else (
    @REM Compare chronological metadata, including seconds, independently of the Windows locale.
    set "BOOTSTRAP_SOURCE=%BOOTSTRAP_ROOT%\Tools\ToolsBootstrap.c"
    powershell.exe -NoLogo -NoProfile -NonInteractive -Command "try { $source = Get-Item -LiteralPath $env:BOOTSTRAP_SOURCE -ErrorAction Stop; $exe = Get-Item -LiteralPath $env:BOOTSTRAP_EXE -ErrorAction Stop; if ($source.LastWriteTimeUtc -gt $exe.LastWriteTimeUtc) { exit 10 }; exit 0 } catch { [Console]::Error.WriteLine($_.Exception.Message); exit 20 }"
    set "freshness_status=!errorlevel!"
    if !freshness_status! equ 10 (
        set build_bootstrap=1
    ) else if !freshness_status! equ 0 (
        set build_bootstrap=0
    ) else (
        echo Failed to check ToolsBootstrap freshness 1>&2
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
)

if !build_bootstrap! equ 1 (
    set SRC_FILE=!BOOTSTRAP_ROOT!\Tools\ToolsBootstrap.c
    set OBJ_FILE=!BOOTSTRAP_DIR!\ToolsBootstrap.obj
    cl.exe /nologo /MTd /Zi /Od /D_DEBUG=1 /Fo"!OBJ_FILE!" /Fd"!BOOTSTRAP_DIR!\ToolsBootstrap-compiler.pdb" /c "!SRC_FILE!" 2>&1
    if !errorlevel! neq 0 (
        echo Failed to build ToolsBootstrap
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
    link /nologo /DEBUG /MANIFEST:EMBED /MANIFESTINPUT:"!BOOTSTRAP_ROOT!\Tools\LongPathAware.manifest" /OUT:"!BOOTSTRAP_EXE!" "!OBJ_FILE!" Shell32.lib 2>&1
    if !errorlevel! neq 0 (
        echo Failed to link ToolsBootstrap
        set "BOOTSTRAP_EXIT=1"
        goto bootstrap_end
    )
)

@REM Execute ToolsBootstrap with original args
"%BOOTSTRAP_EXE%" "%SCRIPT_DIR%" "%SCRIPT_DIR%\Tools" "%SCRIPT_DIR%\_Build" "%SCRIPT_DIR%" %*
set "BOOTSTRAP_EXIT=!errorlevel!"

:bootstrap_end
if defined BOOTSTRAP_ALIAS_ROOT rmdir "%BOOTSTRAP_ALIAS_ROOT%" 2>nul
if "%BOOTSTRAP_PUSHED_UNC%"=="1" popd
endlocal & exit /b %BOOTSTRAP_EXIT%
