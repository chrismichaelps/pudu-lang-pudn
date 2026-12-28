#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds libpudn_webview shared library for Pudu-native desktop WebView FFI.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${SCRIPT_DIR}/../../../player/native/pudn_player" && pwd)"
ACCEL_DIR="$(cd "${SCRIPT_DIR}/../../../core/native/pudn_accel" && pwd)"

bash "${PLAYER_DIR}/build.sh"

OS="$(uname -s)"
if [[ "${OS}" == "Darwin" ]]; then
  clang -fobjc-arc -O3 -Wall -Wextra -Werror -fPIC -shared \
    -I"${SCRIPT_DIR}/include" \
    -I"${PLAYER_DIR}/include" \
    -x objective-c "${SCRIPT_DIR}/src/webview_host.c" -x none \
    "${PLAYER_DIR}/libpudn_player.dylib" \
    "${ACCEL_DIR}/libpudn_accel.dylib" \
    -framework Cocoa -framework WebKit \
    -Wl,-rpath,"${PLAYER_DIR}" \
    -Wl,-rpath,"${ACCEL_DIR}" \
    -o "${SCRIPT_DIR}/libpudn_webview.dylib"
  echo "Built ${SCRIPT_DIR}/libpudn_webview.dylib"
else
  cc -std=c11 -O3 -Wall -Wextra -Werror -fPIC -shared -pthread \
    -I"${SCRIPT_DIR}/include" \
    -I"${PLAYER_DIR}/include" \
    "${SCRIPT_DIR}/src/webview_host.c" \
    "${PLAYER_DIR}/libpudn_player.so" \
    "${ACCEL_DIR}/libpudn_accel.so" \
    -Wl,-rpath,"${PLAYER_DIR}" \
    -Wl,-rpath,"${ACCEL_DIR}" \
    -o "${SCRIPT_DIR}/libpudn_webview.so"
  echo "Built ${SCRIPT_DIR}/libpudn_webview.so"
fi
