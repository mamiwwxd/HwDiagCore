@echo off
setlocal

net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [ERROR] Administrator privileges required.
    exit /b 1
)

set "SCRIPT_DIR=%~dp0"
if exist "%SCRIPT_DIR%hwdiagcore.sys" (
    set "BIN_DIR=%SCRIPT_DIR%"
) else (
    set "BIN_DIR=%SCRIPT_DIR%..\build\x64\Release"
)
set "SYS_PATH=%BIN_DIR%\hwdiagcore.sys"
set "DST_SYS=%SystemRoot%\System32\drivers\hwdiagcore.sys"

if not exist "%SYS_PATH%" (
    echo [ERROR] Driver binary not found: %SYS_PATH%
    echo         Run scripts\build.cmd first.
    exit /b 1
)

copy /Y "%SYS_PATH%" "%DST_SYS%" >nul
if %errorlevel% neq 0 (
    echo [ERROR] Failed to copy driver to %DST_SYS%.
    exit /b 1
)

sc query hwdiagcore >nul 2>&1
if %errorlevel% neq 0 (
    sc create hwdiagcore type= kernel start= boot error= normal binPath= "\SystemRoot\System32\drivers\hwdiagcore.sys" group= "Filter" DisplayName= "Hardware Diagnostics Core Driver"
    if %errorlevel% neq 0 (
        echo [ERROR] sc create failed.
        exit /b 1
    )
)

sc start hwdiagcore
if %errorlevel% neq 0 (
    echo [ERROR] sc start failed. Ensure test signing is enabled ^(bcdedit /set testsigning on^) or driver is properly signed.
    exit /b 1
)

echo [OK] hwdiagcore installed and started.
exit /b 0
