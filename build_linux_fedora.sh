#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

echo "====================================================================="
echo " Melodia 1.0.0 — Сборка для Linux (Fedora KDE / GCC x86_64)"
echo "====================================================================="

echo "[1/4] Проверка установленных системных инструментов и пакетов Fedora..."
MISSING_PKGS=()
for pkg in gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qtsvg-devel python3-devel python3-pybind11 alsa-lib-devel openssl-devel; do
    if ! rpm -q "$pkg" >/dev/null 2>&1; then
        MISSING_PKGS+=("$pkg")
    fi
done

if [ ${#MISSING_PKGS[@]} -ne 0 ]; then
    echo "[ВНИМАНИЕ] Не найдены следующие системные пакеты разработки:"
    echo "  ${MISSING_PKGS[*]}"
    echo "Установите их командой:"
    echo "  sudo dnf install ${MISSING_PKGS[*]}"
    echo "(Продолжаем попытку конфигурации CMake...)"
fi

if ! command -v cargo >/dev/null 2>&1; then
    echo "[ОШИБКА] Не найден cargo (Rust toolchain). Установите rustup или пакеты rust/cargo."
    exit 1
fi

echo "[2/4] Конфигурация CMake (пресет fedora-gcc)..."
build_dir=${MELODIA_BUILD_DIR:-build/fedora-gcc}
if [[ -z ${MELODIA_BUILD_DIR:-} && -f "$build_dir/CMakeCache.txt" ]] &&
   ! grep -Fxq "CMAKE_HOME_DIRECTORY:INTERNAL=$PWD" "$build_dir/CMakeCache.txt"; then
    path_hash=$(printf '%s' "$PWD" | sha256sum)
    build_dir="build/fedora-gcc-${path_hash:0:12}"
    echo "Кэш относится к другому пути. Использую $build_dir"
fi
if command -v ninja >/dev/null 2>&1; then
    cmake --preset fedora-gcc -B "$build_dir"
else
    cmake -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DMELODIA_USE_CORROSION=OFF
fi

echo "[3/4] Компиляция Rust Audio Engine и C++20 / Qt6 интерфейса Melodia..."
cmake --build "$build_dir"

echo "[4/4] Готово!"
echo "Бинарный файл: $build_dir/Melodia"
echo "Тест плагинов: ctest --test-dir $build_dir --output-on-failure"
echo "====================================================================="
