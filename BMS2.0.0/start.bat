@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

echo Nexus Banking Deployment Launcher
set /p choice="Select mode [1=Banking App, 2=Admin Panel, 3=Both, 4=LAN Access]: "

if "%choice%"=="1" (
    if exist "nexus_banking_core.exe" (
        echo Starting banking app...
        nexus_banking_core.exe
    ) else (
        echo Banking app binary not found. Building it now...
        call build_cpp.bat
        if exist "nexus_banking_core.exe" (
            nexus_banking_core.exe
        )
    )
) else if "%choice%"=="2" (
    call :launch_admin_panel
) else if "%choice%"=="3" (
    if exist "nexus_banking_core.exe" (
        start "Nexus Banking App" nexus_banking_core.exe
    ) else (
        echo Banking app binary not found. Building it now...
        call build_cpp.bat
        if exist "nexus_banking_core.exe" (
            start "Nexus Banking App" nexus_banking_core.exe
        )
    )
    call :launch_admin_panel
) else if "%choice%"=="4" (
    echo Starting admin panel for LAN access...
    call :get_local_ip
    if defined LAN_IP (
        echo LAN URL: http://%LAN_IP%:5000/login
    ) else (
        echo LAN URL: http://YOUR_PC_IP:5000/login
    )
    call :launch_admin_panel
) else (
    echo Invalid selection.
)

endlocal
exit /b 0

:launch_admin_panel
set "PYTHON_EXE="
if exist ".venv\Scripts\python.exe" (
    set "PYTHON_EXE=.venv\Scripts\python.exe"
) else if exist "python.exe" (
    set "PYTHON_EXE=python.exe"
) else (
    where.exe python >nul 2>&1
    if not errorlevel 1 set "PYTHON_EXE=python"
)

if defined PYTHON_EXE (
    echo Starting admin panel...
    "%PYTHON_EXE%" -m pip show waitress >nul 2>&1
    if not errorlevel 1 (
        echo Using Windows-compatible WSGI server...
        "%PYTHON_EXE%" -m waitress --listen=0.0.0.0:5000 admin_panel.app:app
    ) else (
        echo Waitress is not installed. Using Flask runtime for local testing.
        "%PYTHON_EXE%" admin_panel\app.py
    )
) else (
    echo Python environment not found. Run setup first.
)
exit /b 0

:get_local_ip
set "LAN_IP="
for /f "tokens=2 delims=:" %%a in ('ipconfig ^| findstr /R /C:"IPv4 Address"') do (
    set "IP=%%a"
    set "IP=!IP: =!"
    echo !IP! | findstr /R /C:"^169\.254\." >nul
    if errorlevel 1 (
        if not defined LAN_IP set "LAN_IP=!IP!"
    )
)
exit /b 0
