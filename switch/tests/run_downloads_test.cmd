@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo vcvars64.bat failed
    exit /b 1
)
cd /d "%~dp0"
if not exist build_downloads mkdir build_downloads

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_downloads\ /Fe:build_downloads\test_downloads.exe test_downloads.cpp ..\source\core\downloads.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_downloads\test_downloads.exe
exit /b %errorlevel%
