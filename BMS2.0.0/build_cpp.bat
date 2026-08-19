@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo Building Nexus Banking Core...

set "CXXFLAGS=-std=c++17 -O2 -static-libgcc -static-libstdc++"
set "CXX=C:\msys64\ucrt64\bin\g++.exe"
if not exist "%CXX%" set "CXX="
set "MARIADB_INCLUDE="
set "MARIADB_LIB="
set "MYSQL_INCLUDE="
set "MYSQL_LIB="

if exist "C:\msys64\ucrt64\include\mariadb\mysql.h" (
    set "MARIADB_INCLUDE=C:\msys64\ucrt64\include\mariadb"
    set "MARIADB_LIB=C:\msys64\ucrt64\lib"
)

if not defined CXX if exist "C:\msys64\mingw64\bin\g++.exe" set "CXX=C:\msys64\mingw64\bin\g++.exe"
if not defined CXX if exist "C:\msys64\clang64\bin\clang++.exe" set "CXX=C:\msys64\clang64\bin\clang++.exe"
if not defined CXX if exist "C:\Program Files\mingw-w64\bin\g++.exe" set "CXX=C:\Program Files\mingw-w64\bin\g++.exe"
if not defined CXX if exist "C:\Program Files\LLVM\bin\clang++.exe" set "CXX=C:\Program Files\LLVM\bin\clang++.exe"

if exist "C:\Program Files\MySQL\MySQL Server 8.0\include\mysql.h" (
    set "MYSQL_INCLUDE=C:\Program Files\MySQL\MySQL Server 8.0\include"
)

if exist "C:\Program Files\MySQL\MySQL Server 8.0\lib\libmysql.lib" (
    set "MYSQL_LIB=C:\Program Files\MySQL\MySQL Server 8.0\lib"
)

if not defined CXX (
    where.exe g++ >nul 2>&1
    if not errorlevel 1 (
        for /f "delims=" %%I in ('where.exe g++') do set "CXX=%%I"
    )
)

if defined CXX echo Compiler: %CXX%

if defined CXX (
    for %%I in ("%CXX%") do set "PATH=%%~dpI;%PATH%"
    if defined MYSQL_INCLUDE (
        "%CXX%" %CXXFLAGS% src\main.cpp -I src -I "%MYSQL_INCLUDE%" -L "%MYSQL_LIB%" -lmysql -o nexus_banking_core.exe
    ) else if defined MARIADB_INCLUDE (
        "%CXX%" %CXXFLAGS% src\main.cpp -I src -I "%MARIADB_INCLUDE%" -L "%MARIADB_LIB%" -lmariadb -o nexus_banking_core.exe
    ) else (
        "%CXX%" %CXXFLAGS% src\main.cpp -I src -o nexus_banking_core.exe
    )
    if not errorlevel 1 (
        if exist "C:\msys64\ucrt64\bin\libgcc_s_seh-1.dll" copy /Y "C:\msys64\ucrt64\bin\libgcc_s_seh-1.dll" . >nul
        if exist "C:\msys64\ucrt64\bin\libstdc++-6.dll" copy /Y "C:\msys64\ucrt64\bin\libstdc++-6.dll" . >nul
        if exist "C:\msys64\ucrt64\bin\libwinpthread-1.dll" copy /Y "C:\msys64\ucrt64\bin\libwinpthread-1.dll" . >nul
        if exist "C:\Program Files\MySQL\MySQL Server 8.0\lib\libmysql.dll" copy /Y "C:\Program Files\MySQL\MySQL Server 8.0\lib\libmysql.dll" . >nul
        echo Build completed successfully.
        endlocal
        exit /b 0
    )
)

echo Build failed.
echo Install MSYS2 UCRT64 g++ or add g++.exe to PATH, then rerun this script.
echo MySQL client headers detected at: %MYSQL_INCLUDE%
echo MySQL client libraries detected at: %MYSQL_LIB%
endlocal
exit /b 1
