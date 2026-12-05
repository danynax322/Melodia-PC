@echo off
setlocal
cd /d "%~dp0.."
set "BUILD_DIR=build\windows-msvc"
if defined MELODIA_WINDOWS_BUILD_DIR set "BUILD_DIR=%MELODIA_WINDOWS_BUILD_DIR%"

set "QT_DIR=%~dp0..\qt6_sdk\6.8.1\msvc2022_64"
if not exist "%QT_DIR%\bin\moc.exe" set "QT_DIR=%~dp0..\qt6_sdk\6.7.3\msvc2019_64"
set "PATH=%QT_DIR%\bin;%PATH%"
cmake --build "%BUILD_DIR%" --config Release
if errorlevel 1 exit /b 1
ctest --test-dir "%BUILD_DIR%" -C Release --output-on-failure
exit /b %errorlevel%
