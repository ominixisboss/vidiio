@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo vcvars64.bat failed
    exit /b 1
)
cd /d "%~dp0"
if not exist build_torrent mkdir build_torrent
cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_torrent\ /Fe:build_torrent\test_torrent.exe test_torrent.cpp ..\source\core\torrent.cpp ..\source\core\mse.cpp
if errorlevel 1 exit /b 1
build_torrent\test_torrent.exe
exit /b %errorlevel%
