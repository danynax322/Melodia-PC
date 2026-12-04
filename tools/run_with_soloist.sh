#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd "$(dirname "$0")/.." && pwd)
binary=${SOLOIST_BIN:-"$project_dir/build/soloist/soloist"}
if [[ -z ${SOLOIST_BIN:-} && ! -x "$binary" ]]; then
    binary=$(command -v soloist || true)
fi
setup_key=false
if [[ ${1:-} == --setup-key ]]; then
    setup_key=true
    shift
fi
melodia=${1:-}

if [[ ! -x "$binary" || ! -x "$melodia" ]]; then
    echo "Использование: SOLOIST_BIN=/путь/к/soloist $0 [--setup-key] /путь/к/Melodia [аргументы Melodia]" >&2
    exit 2
fi
shift
melodia_python=${MELODIA_PYTHON:-"$project_dir/build/melodia-python/bin/python"}
if [[ -x "$melodia_python" ]]; then
    python_paths=$("$melodia_python" -c 'import os, sysconfig; print(os.pathsep.join(dict.fromkeys(sysconfig.get_path(k) for k in ("purelib", "platlib"))))')
    export PYTHONPATH="$python_paths${PYTHONPATH:+:$PYTHONPATH}"
fi

umask 077
export MELODIA_SOLOIST_DATA_DIR="${MELODIA_SOLOIST_DATA_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/melodia/soloist}"
cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/melodia/soloist"
mkdir -p -- "$MELODIA_SOLOIST_DATA_DIR" "$cache_dir"

if $setup_key; then
    read -rs -p "Spotify Soloist API key: " soloist_key
    printf '\n' >&2
    if [[ -z "$soloist_key" ]]; then
        echo "Для запуска Soloist нужен персональный ключ Spotify Premium." >&2
        exit 2
    fi
    printf '%s\n' "$soloist_key" | "$binary" setup-api-key --data-dir "$MELODIA_SOLOIST_DATA_DIR"
    unset soloist_key
fi

"$binary" --device-name "Melodia (Soloist)" \
    --data-dir "$MELODIA_SOLOIST_DATA_DIR" --cache-dir "$cache_dir" \
    --cache-size 256 --ws 127.0.0.1:0 &
soloist_pid=$!
trap 'kill "$soloist_pid" 2>/dev/null || true; wait "$soloist_pid" 2>/dev/null || true' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for (( tick=0; tick<100; ++tick )); do
    kill -0 "$soloist_pid" 2>/dev/null || { wait "$soloist_pid"; exit 1; }
    if [[ -s "$MELODIA_SOLOIST_DATA_DIR/ws.port" ]] &&
       [[ $(cat "$MELODIA_SOLOIST_DATA_DIR/soloist.pid" 2>/dev/null) == "$soloist_pid" ]]; then
        "$melodia" "$@" &
        melodia_pid=$!
        trap 'kill -INT "$melodia_pid" 2>/dev/null || true; wait "$melodia_pid" 2>/dev/null || true; exit 130' INT
        trap 'kill -TERM "$melodia_pid" 2>/dev/null || true; wait "$melodia_pid" 2>/dev/null || true; exit 143' TERM
        wait "$melodia_pid"
        exit
    fi
    sleep 0.1
done
echo "Spotify Soloist не открыл локальный WebSocket." >&2
exit 1
