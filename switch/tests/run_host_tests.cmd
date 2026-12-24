@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo vcvars64.bat failed
    exit /b 1
)
cd /d "%~dp0"
if not exist build_host mkdir build_host
cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\host_tests.exe test_core.cpp ..\source\core\addons.cpp ..\source\core\cinemeta.cpp ..\source\core\verifier.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\host_tests.exe
exit /b %errorlevel%
