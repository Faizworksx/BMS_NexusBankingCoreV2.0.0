@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo Nexus BMS MySQL Setup
echo This will create/update the MySQL database, app user, schema, import data, and verify access.
echo.

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\apply_mysql_setup.ps1"
if errorlevel 1 (
    echo.
    echo MySQL setup failed. Check the error above.
    pause
    exit /b 1
)

echo.
echo MySQL setup completed successfully.
pause
exit /b 0
