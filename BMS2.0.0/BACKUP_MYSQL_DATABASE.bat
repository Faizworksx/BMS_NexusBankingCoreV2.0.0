@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo Nexus BMS MySQL Backup
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\backup_mysql_database.ps1"
if errorlevel 1 (
    echo.
    echo Backup failed. Check the error above.
    pause
    exit /b 1
)

echo.
echo Backup completed successfully.
pause
exit /b 0
