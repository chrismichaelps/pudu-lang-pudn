#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds the lightweight native macOS PUDN.app bundle embedding libpudn_player.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${SCRIPT_DIR}/../../../player/native/pudn_player" && pwd)"
ACCEL_DIR="$(cd "${SCRIPT_DIR}/../../../core/native/pudn_accel" && pwd)"
APP_DIR="${SCRIPT_DIR}/PUDN.app"

bash "${PLAYER_DIR}/build.sh"

mkdir -p "${APP_DIR}/Contents/MacOS" "${APP_DIR}/Contents/Frameworks"
cp "${SCRIPT_DIR}/Info.plist" "${APP_DIR}/Contents/Info.plist"
cp "${PLAYER_DIR}/libpudn_player.dylib" "${APP_DIR}/Contents/Frameworks/"
cp "${ACCEL_DIR}/libpudn_accel.dylib" "${APP_DIR}/Contents/Frameworks/"

clang -fobjc-arc -O3 -Wall -Wextra -Werror \
  -I"${PLAYER_DIR}/include" \
  "${SCRIPT_DIR}/pudn_desktop.m" \
  "${PLAYER_DIR}/libpudn_player.dylib" \
  "${ACCEL_DIR}/libpudn_accel.dylib" \
  -framework Cocoa -framework WebKit \
  -Wl,-rpath,@executable_path/../Frameworks \
  -Wl,-rpath,"${PLAYER_DIR}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${APP_DIR}/Contents/MacOS/pudn_desktop"

echo "Built native macOS app bundle: ${APP_DIR} ($(du -sh "${APP_DIR}" | awk '{print $1}'))"
