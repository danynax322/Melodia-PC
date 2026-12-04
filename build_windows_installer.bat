@echo off
setlocal
cd /d "%~dp0"
set "BUILD_DIR=build\windows-msvc"
if defined MELODIA_WINDOWS_BUILD_DIR set "BUILD_DIR=%MELODIA_WINDOWS_BUILD_DIR%"
if not defined MELODIA_INSTALLER_VERSION set "MELODIA_INSTALLER_VERSION=1.0.0"
where ISCC.exe >nul 2>nul
if errorlevel 1 (
    echo Put Inno Setup 6 ISCC.exe on PATH before running this script.
    exit /b 1
)
call build_win11_x64.bat
if errorlevel 1 exit /b 1
set "STAGE=%CD%\%BUILD_DIR%\installer-stage-%RANDOM%-%RANDOM%"
python packaging\windows\stage_runtime.py "%BUILD_DIR%\Release" "%STAGE%"
if errorlevel 1 exit /b 1
python packaging\bundle_notices.py windows "%STAGE%" "%BUILD_DIR%\Release"
if errorlevel 1 exit /b 1
ISCC.exe "/DStageDir=%STAGE%" "/DMelodiaVersion=%MELODIA_INSTALLER_VERSION%" "/O%CD%\%BUILD_DIR%" packaging\windows\Melodia.iss
exit /b %errorlevel%
