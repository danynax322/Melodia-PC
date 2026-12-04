@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set "CARGO_HOME=%USERPROFILE%\.cargo"
set "RUSTUP_HOME=%USERPROFILE%\.rustup"
set "CARGO_BIN=%CARGO_HOME%\bin"
set "TOOLCHAIN_NAME=stable-x86_64-pc-windows-msvc"
set "TOOLCHAIN_BIN=%RUSTUP_HOME%\toolchains\%TOOLCHAIN_NAME%\bin"

set "CARGO_PROFILE_RELEASE_DEBUG=false"
set "CARGO_PROFILE_RELEASE_STRIP=symbols"
set "CARGO_PROFILE_DEV_DEBUG=false"

echo [1/4] Checking and verifying Rust toolchain...

if not exist "%CARGO_BIN%\rustup.exe" (
    echo [ERROR] Install Rustup for MSVC x64 and rerun this script.
    exit /b 1
)

"%CARGO_BIN%\rustup.exe" toolchain install %TOOLCHAIN_NAME% --profile minimal
if errorlevel 1 exit /b 1
"%TOOLCHAIN_BIN%\rustc.exe" --version
if errorlevel 1 exit /b 1

set "PATH=%TOOLCHAIN_BIN%;%CARGO_BIN%;C:\Program Files\Git\cmd;%PATH%"

set "TOOLCHAIN_BIN_CMAKE=%TOOLCHAIN_BIN:\=/%"
set "QT_VER=6.8.1"
set "QT_ARCH=win64_msvc2022_64"
set "QT_DIR=%~dp0qt6_sdk\6.8.1\msvc2022_64"

if exist "%~dp0qt6_sdk\6.7.3\msvc2019_64\lib\cmake\Qt6\Qt6Config.cmake" (
    set "QT_VER=6.7.3"
    set "QT_ARCH=win64_msvc2019_64"
    set "QT_DIR=%~dp0qt6_sdk\6.7.3\msvc2019_64"
)

echo [2/4] Checking Python dependencies and Qt6 SDK...
python -m pip install -r python_services/requirements.txt aqtinstall
if errorlevel 1 exit /b 1
for /f "delims=" %%P in ('python -c "import sys; print(sys.executable)"') do set "PYTHON_EXE=%%P"
if not defined PYTHON_EXE exit /b 1

if not exist "%QT_DIR%\bin\syncqt.exe" (
    if exist "%QT_DIR%\libexec\syncqt.exe" copy /y "%QT_DIR%\libexec\syncqt.exe" "%QT_DIR%\bin\syncqt.exe" >nul
)

set "NEED_QT_INSTALL=0"
if not exist "%QT_DIR%\lib\cmake\Qt6Widgets\Qt6WidgetsConfig.cmake" set "NEED_QT_INSTALL=1"
if not exist "%QT_DIR%\bin\moc.exe" set "NEED_QT_INSTALL=1"

if "!NEED_QT_INSTALL!"=="1" (
    echo Installing complete Qt 6.8.1 win64_msvc2022_64 SDK...
    set "QT_VER=6.8.1"
    set "QT_ARCH=win64_msvc2022_64"
    set "QT_DIR=%~dp0qt6_sdk\6.8.1\msvc2022_64"
    python -m aqt install-qt windows desktop 6.8.1 win64_msvc2022_64 -O "%~dp0qt6_sdk"
    if errorlevel 1 exit /b 1
    if not exist "!QT_DIR!\bin\syncqt.exe" (
        if exist "!QT_DIR!\libexec\syncqt.exe" copy /y "!QT_DIR!\libexec\syncqt.exe" "!QT_DIR!\bin\syncqt.exe" >nul
    )
)

set "QT_DIR_CMAKE=%QT_DIR:\=/%"

echo [3/4] Configuring CMake x64 project for Melodia 1.0.0...
set "BUILD_DIR=build\windows-msvc"
if defined MELODIA_WINDOWS_BUILD_DIR set "BUILD_DIR=%MELODIA_WINDOWS_BUILD_DIR%"

cmake -S . -B "%BUILD_DIR%" -A x64 ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_PREFIX_PATH="%QT_DIR_CMAKE%" ^
    -DPython3_EXECUTABLE="%PYTHON_EXE%" ^
    -DCARGO_EXECUTABLE="%TOOLCHAIN_BIN_CMAKE%/cargo.exe"

if %errorlevel% neq 0 (
    echo [ERROR] CMake configuration failed!
    if not defined CI pause
    exit /b 1
)

echo [4/4] Compiling Rust audio engine, tests, and Melodia 1.0.0 C++20 UI...
cmake --build "%BUILD_DIR%" --config Release --parallel

if %errorlevel% neq 0 (
    echo [ERROR] Build failed!
    if not defined CI pause
    exit /b 1
)

set "APP_DIR=%BUILD_DIR%\Release"
if not exist "%APP_DIR%\Melodia.exe" exit /b 1
"%QT_DIR%\bin\windeployqt.exe" --release --no-translations "%APP_DIR%\Melodia.exe"
if errorlevel 1 exit /b 1

set "PATH=%QT_DIR%\bin;%PATH%"
if not defined MELODIA_WINDOWS_DEFER_TESTS (
    ctest --test-dir "%BUILD_DIR%" -C Release --timeout 120 --output-on-failure
    if errorlevel 1 exit /b 1
)
if defined GITHUB_PATH echo %QT_DIR%\bin>>"%GITHUB_PATH%"

echo App: "%APP_DIR%\Melodia.exe"
