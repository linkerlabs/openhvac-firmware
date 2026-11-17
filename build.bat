@echo off
setlocal

REM ============================================================================
REM LinkerLabs OpenHVAC - Developer Firmware CLI Launcher
REM ============================================================================

cd /d "%~dp0"

where python >nul 2>&1
if %ERRORLEVEL% equ 0 (
    set "PY_CMD=python"
    goto :exec
)

where py >nul 2>&1
if %ERRORLEVEL% equ 0 (
    set "PY_CMD=py -3"
    goto :exec
)

if exist "C:\Python313\python.exe" (
    set "PY_CMD=C:\Python313\python.exe"
    goto :exec
)

if exist "C:\Python312\python.exe" (
    set "PY_CMD=C:\Python312\python.exe"
    goto :exec
)

echo [ERROR] Python 3.10+ is required but was not found in PATH!
pause
exit /b 1

:exec
"%PY_CMD%" build.py %*
exit /b %ERRORLEVEL%
