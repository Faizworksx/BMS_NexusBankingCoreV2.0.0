@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo Nexus BMS Production Readiness Check
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\run_production_check.ps1"
if errorlevel 1 (
    echo.
    echo Production check failed. Fix the error above before deployment.
    pause
    exit /b 1
)

echo.
echo Production check passed.
pause
exit /b 0
