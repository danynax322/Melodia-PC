@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set "CARGO_HOME=%USERPROFILE%\.cargo"
set "RUSTUP_HOME=%USERPROFILE%\.rustup"
set "CARGO_BIN=%CARGO_HOME%\bin"
set "TOOLCHAIN_NAME=stable-x86_64-pc-windows-msvc"
set "TOOLCHAIN_BIN=%RUSTUP_HOME%\toolchains\%TOOLCHAIN_NAME%\bin"

echo [1/4] Checking and verifying Rust toolchain...

if not exist "%CARGO_BIN%\rustup.exe" (
    echo Downloading rustup-init.exe...
    curl -fL https://static.rust-lang.org/rustup/dist/x86_64-pc-windows-msvc/rustup-init.exe -o rustup-init.exe
    if not exist "rustup-init.exe" (
        curl -L https://win.rustup.rs/x86_64 -o rustup-init.exe
    )
    rustup-init.exe -y --default-toolchain %TOOLCHAIN_NAME% --profile minimal
    del /q rustup-init.exe 2>nul
)

"%TOOLCHAIN_BIN%\rustc.exe" --version >nul 2>&1
if %errorlevel% neq 0 (
    echo Toolchain %TOOLCHAIN_NAME% is missing or incomplete. Reinstalling...
    if exist "%RUSTUP_HOME%\toolchains\%TOOLCHAIN_NAME%" (
        rmdir /s /q "%RUSTUP_HOME%\toolchains\%TOOLCHAIN_NAME%"
    )
    "%CARGO_BIN%\rustup.exe" toolchain install %TOOLCHAIN_NAME% --profile minimal
    "%CARGO_BIN%\rustup.exe" default %TOOLCHAIN_NAME%
)

"%TOOLCHAIN_BIN%\rustc.exe" --version
if %errorlevel% neq 0 (
    echo [ERROR] Rust compiler failed to run from "%TOOLCHAIN_BIN%\rustc.exe"!
    pause
    exit /b 1
)

set "PATH=%TOOLCHAIN_BIN%;%CARGO_BIN%;C:\Program Files\Git\cmd;%PATH%"

set "TOOLCHAIN_BIN_CMAKE=%TOOLCHAIN_BIN:\=/%"
set "QT_DIR=%~dp0qt6_sdk\6.7.3\msvc2019_64"
set "QT_DIR_CMAKE=%QT_DIR:\=/%"

echo [2/4] Checking Python dependencies and Qt6 SDK...
pip install -r python_services/requirements.txt aqtinstall
if not exist "%QT_DIR%\lib\cmake\Qt6\Qt6Config.cmake" (
    python -m aqt install-qt windows desktop 6.7.3 win64_msvc2019_64 -O "%~dp0qt6_sdk"
)

echo [3/4] Configuring CMake x64 project for Melodia v3.1...
if exist "build\CMakeCache.txt" (
    del /f /q "build\CMakeCache.txt"
)

cmake -B build -A x64 ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_PREFIX_PATH="%QT_DIR_CMAKE%" ^
    -DRust_RESOLVE_RUSTUP_TOOLCHAINS=OFF ^
    -DRust_COMPILER="%TOOLCHAIN_BIN_CMAKE%/rustc.exe" ^
    -DRust_CARGO="%TOOLCHAIN_BIN_CMAKE%/cargo.exe"

if %errorlevel% neq 0 (
    echo [ERROR] CMake configuration failed!
    pause
    exit /b 1
)

echo [4/4] Compiling Rust audio engine and Melodia C++20 UI...
cmake --build build --config Release --parallel

if %errorlevel% neq 0 (
    echo [ERROR] Build failed!
    pause
    exit /b 1
)

if exist "build\Release\Melodia.exe" (
    "%QT_DIR%\bin\windeployqt.exe" --release --no-translations "build\Release\Melodia.exe"
)

echo =====================================================================
echo Done! Launch: build\Release\Melodia.exe
echo =====================================================================
pause
