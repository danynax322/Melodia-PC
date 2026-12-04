#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"

if [[ $# != 1 || ! -x "$1/Melodia" ]]; then
    echo "Использование: $0 <каталог-сборки>" >&2
    exit 2
fi
binary=$(realpath -- "$1/Melodia")
# Compilers can embed source and registry paths in panic and diagnostic strings.
for local_prefix in "$PWD/" "${CARGO_HOME:-$HOME/.cargo}/registry/"; do
    if LC_ALL=C grep -aF -- "$local_prefix" "$binary" >/dev/null; then
        echo "В Release-бинарнике остался локальный путь сборки. Пересоберите Melodia перед упаковкой." >&2
        exit 1
    fi
done
python=${MELODIA_PACKAGE_PYTHON:-python3}
readarray -t layout < <("$python" -c 'import sysconfig; print(sysconfig.get_path("stdlib")); print(sysconfig.get_config_var("LIBDIR")); print(sysconfig.get_config_var("INSTSONAME"))')
if [[ ${#layout[@]} != 3 ]] || ! ldd "$binary" | grep -F "${layout[2]}" >/dev/null; then
    echo "Версия Python для упаковки должна совпадать с библиотекой Python в Melodia." >&2
    exit 1
fi

stage=$(mktemp -d "$PWD/build/appimage.XXXXXXXX")
appdir="$stage/AppDir"
python_stdlib="$appdir/usr/$(basename "$(dirname "${layout[0]}")")/$(basename "${layout[0]}")"
mkdir -p -- "$appdir/usr/bin/config" "$appdir/usr/libexec" "$python_stdlib"
for directory in assets docs plugins python_services themes; do
    tar -C "$PWD" --exclude=__pycache__ --exclude=assets/covers -cf - "$directory" |
        tar -C "$appdir/usr/bin" -xf -
done
cp -- config/settings.default.json "$appdir/usr/bin/config/"
cp -- assets/app_icon.png "$stage/melodia.png"
tar -C "${layout[0]}" --exclude=site-packages --exclude=__pycache__ --exclude=test --exclude=tests -cf - . |
    tar -C "$python_stdlib" -xf -
"$python" -m venv "$stage/pip"
"$stage/pip/bin/python" -m pip install --no-compile --ignore-installed --target "$stage/wheels" \
    -r python_services/requirements.txt
mkdir -p -- "$python_stdlib/site-packages"
# pip's generated command-line launchers point to the temporary build interpreter.
tar -C "$stage/wheels" --exclude='./bin' -cf - . |
    tar -C "$python_stdlib/site-packages" -xf -

deploy_args=()
while IFS= read -r -d '' library; do
    deploy_args+=(--deploy-deps-only "$library")
done < <(find "$python_stdlib" -type f -name '*.so' -print0)
export APPIMAGE_EXTRACT_AND_RUN=1 NO_STRIP=1
export QMAKE=${QMAKE:-qmake6}
export EXTRA_PLATFORM_PLUGINS=${EXTRA_PLATFORM_PLUGINS:-libqwayland.so}
project_dir=$PWD
cd -- "$stage"
linuxdeploy --appdir "$appdir" --executable "$binary" --library "${layout[1]}/${layout[2]}" \
    --desktop-file "$project_dir/packaging/appimage/melodia.desktop" --icon-file "$stage/melodia.png" \
    --custom-apprun "$project_dir/packaging/appimage/AppRun" "${deploy_args[@]}" --plugin qt
# linuxdeploy also collects input plugins installed on the host. Melodia does not use Virtual Keyboard.
find "$appdir/usr" -depth \( -name 'libqtvirtualkeyboardplugin.so' -o -name 'libQt6VirtualKeyboard.so*' \
    -o -name 'libqpdf.so' -o -name 'libQt6Pdf.so*' \) -delete
"$python" "$project_dir/packaging/bundle_notices.py" fedora "$appdir" "$(dirname "$binary")"
linuxdeploy --appdir "$appdir" --output appimage
package_version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$(dirname "$binary")/CMakeCache.txt")
: "${package_version:?Missing CMake project version}"
package="$stage/Melodia-$package_version-Linux-x86_64.AppImage"
mv -- "$stage/Melodia-x86_64.AppImage" "$package"
echo "AppImage: $package"
