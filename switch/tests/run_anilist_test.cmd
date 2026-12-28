@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo vcvars64.bat failed
    exit /b 1
)
cd /d "%~dp0"
if not exist build_anilist mkdir build_anilist

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_anilist\ /Fe:build_anilist\test_anilist.exe test_anilist.cpp ..\source\core\anilist.cpp ..\source\core\addons.cpp ..\source\core\cinemeta.cpp ..\source\core\tmdb.cpp ..\source\core\anime_matches.cpp ..\source\core\progress.cpp ..\source\core\subtitles.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_anilist\test_anilist.exe
exit /b %errorlevel%
