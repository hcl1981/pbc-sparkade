#!/usr/bin/env bash
#
# Baut SPARKADE für den PicoBoy Color Plus.
#
#   ./build.sh          bauen, Ergebnis: dist/sparkade.uf2
#   ./build.sh clean    Bauordner löschen und neu bauen
#
# Gebraucht werden cmake, arm-none-eabi-gcc und das Pico SDK (ab 2.1). Zeigt
# PICO_SDK_PATH auf ein SDK, wird es benutzt; sonst lädt CMake es selbst.
set -euo pipefail
HIER="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
[ "${1:-}" = clean ] && rm -rf "${HIER}/build"
if [ -z "${PICO_SDK_PATH:-}" ]; then
    export PICO_SDK_FETCH_FROM_GIT=1
fi
export PICOTOOL_FETCH_FROM_GIT_PATH="${PICOTOOL_FETCH_FROM_GIT_PATH:-${HOME}/.cache/pbc_plus_picotool}"
cmake -S "${HIER}" -B "${HIER}/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "${HIER}/build" -j"$(nproc)"
mkdir -p "${HIER}/dist"
cp "${HIER}/build/sparkade.uf2" "${HIER}/dist/sparkade.uf2"
echo "fertig: dist/sparkade.uf2"
