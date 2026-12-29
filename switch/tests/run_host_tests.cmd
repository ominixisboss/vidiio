@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo vcvars64.bat failed
    exit /b 1
)
cd /d "%~dp0"
if not exist build_host mkdir build_host

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\host_tests.exe test_core.cpp ..\source\core\addons.cpp ..\source\core\onepace.cpp ..\source\core\nami.cpp ..\source\core\cinemeta.cpp ..\source\core\verifier.cpp ..\source\core\animeprefs.cpp ..\source\core\framestats.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\host_tests.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_subtitles.exe test_subtitles.cpp ..\source\core\subtitles.cpp ..\source\core\addons.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_subtitles.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_progress.exe test_progress.cpp ..\source\core\progress.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_progress.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_favorites.exe test_favorites.cpp ..\source\core\favorites.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_favorites.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_upnext.exe test_upnext.cpp ..\source\core\upnext.cpp
if errorlevel 1 exit /b 1
build_host\test_upnext.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_posters.exe test_posters.cpp
if errorlevel 1 exit /b 1
build_host\test_posters.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_sdmigrate.exe test_sdmigrate.cpp
if errorlevel 1 exit /b 1
build_host\test_sdmigrate.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_anilist.exe test_anilist.cpp ..\source\core\anilist.cpp ..\source\core\addons.cpp ..\source\core\cinemeta.cpp ..\source\core\tmdb.cpp ..\source\core\anime_matches.cpp ..\source\core\progress.cpp ..\source\core\subtitles.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_anilist.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_downloads.exe test_downloads.cpp ..\source\core\downloads.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_downloads.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_torrent.exe test_torrent.cpp ..\source\core\torrent.cpp ..\source\core\mse.cpp
if errorlevel 1 exit /b 1
build_host\test_torrent.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_theme.exe test_theme.cpp ..\source\core\theme.cpp
if errorlevel 1 exit /b 1
build_host\test_theme.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_arcprogress.exe test_arcprogress.cpp ..\source\core\arcprogress.cpp ..\source\core\log.cpp
if errorlevel 1 exit /b 1
build_host\test_arcprogress.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_stallguard.exe test_stallguard.cpp ..\source\core\stallguard.cpp
if errorlevel 1 exit /b 1
build_host\test_stallguard.exe
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /EHsc /MD /W3 /utf-8 /I "..\source" /I "." /Fo:build_host\ /Fe:build_host\test_watchguide.exe test_watchguide.cpp ..\source\core\watchguide.cpp
if errorlevel 1 exit /b 1
build_host\test_watchguide.exe
exit /b %errorlevel%
