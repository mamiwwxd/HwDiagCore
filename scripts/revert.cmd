@echo off
setlocal

net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [ERROR] Administrator privileges required.
    exit /b 1
)

sc query hwdiagcore >nul 2>&1
if %errorlevel% equ 0 (
    sc stop hwdiagcore >nul 2>&1
    sc delete hwdiagcore
)

if exist "%SystemRoot%\System32\drivers\hwdiagcore.sys" (
    del /F /Q "%SystemRoot%\System32\drivers\hwdiagcore.sys"
)

echo [OK] hwdiagcore stopped, service deleted, and binary removed.
exit /b 0
