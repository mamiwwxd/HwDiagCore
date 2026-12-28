@echo off
setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
set "ROOT_DIR=%SCRIPT_DIR%.."
set "SLN_PATH=%ROOT_DIR%\Spoofer.sln"

if not exist "%SLN_PATH%" (
    echo [ERROR] Solution not found: %SLN_PATH%
    exit /b 1
)

where msbuild >nul 2>&1
if %errorlevel% neq 0 (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if not exist "!VSWHERE!" (
        echo [ERROR] MSBuild not in PATH and vswhere.exe not found.
        echo         Install Visual Studio 2022 with C++ Desktop and WDK 10.0.26100.
        exit /b 1
    )

    for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.Component.MSBuild -property installationPath`) do (
        set "VS_PATH=%%i"
    )

    if not defined VS_PATH (
        echo [ERROR] No Visual Studio installation with MSBuild found.
        exit /b 1
    )

    if exist "!VS_PATH!\Common7\Tools\VsDevCmd.bat" (
        call "!VS_PATH!\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >nul
    ) else (
        echo [ERROR] VsDevCmd.bat not found under "!VS_PATH!".
        exit /b 1
    )
)

echo [BUILD] Building Release^|x64 with /W4...
msbuild "%SLN_PATH%" /t:Build /p:Configuration=Release /p:Platform=x64 /m /v:minimal
set "RC=%errorlevel%"
if %RC% neq 0 (
    echo [ERROR] Build failed with exit code %RC%.
    exit /b %RC%
)

echo [BUILD] Succeeded. Outputs in "%ROOT_DIR%\build\x64\Release\".
exit /b 0
