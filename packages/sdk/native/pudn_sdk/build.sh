#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds libpudn_sdk and the pudn command. Set SANITIZE to thread, address, or
# undefined for an instrumented build of everything underneath as well. Set
# PREFIX to also install the library, header, and command under that folder.
set -euo pipefail

SDK_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${SDK_DIR}/../../../player/native/pudn_player" && pwd)"
ACCEL_DIR="$(cd "${SDK_DIR}/../../../core/native/pudn_accel" && pwd)"
OUT_DIR="${OUT_DIR:-${SDK_DIR}}"
CC_BIN="${CC:-clang}"
EXT="so"
NAME_FLAG="-Wl,-soname,libpudn_sdk.so"
SOURCES=(json_doc descriptor link net mp4_probe media_probe subtitle publisher lan_discovery secure_wire wan_relay stream_engine peer_wire http_core http_server)
FLAGS=(-std=c11 -O3 -Wall -Wextra -Werror -fPIC -pthread)

if [[ "$(uname -s)" == "Darwin" ]]; then
  EXT="dylib"
  # A program can then carry the library and load it from any folder
  NAME_FLAG="-Wl,-install_name,@rpath/libpudn_sdk.dylib"
  FEATURES=(-D_DARWIN_C_SOURCE)
  LIBRARIES=(-lm)
else
  FEATURES=(-D_GNU_SOURCE)
  LIBRARIES=(-lm -ldl)
fi
if [[ -n "${SANITIZE:-}" ]]; then
  FLAGS+=("-fsanitize=${SANITIZE}" -g -O1 -fno-omit-frame-pointer)
fi

ENGINE=()
for name in "${SOURCES[@]}"; do ENGINE+=("${PLAYER_DIR}/src/${name}.c"); done
while IFS= read -r file; do ENGINE+=("${file}"); done < <(find "${ACCEL_DIR}/src" -name '*.c' | sort)
for name in storage location router tls web directory object activity websocket tunnel relay gate mirror choice rank queue changes invite notice circle drop talk channel peer courier finder transfer persist gateway session manage flat; do ENGINE+=("${SDK_DIR}/src/${name}.c"); done
INCLUDES=(-I"${SDK_DIR}/include" -I"${SDK_DIR}/src" -I"${PLAYER_DIR}/include" -I"${ACCEL_DIR}/include")

mkdir -p "${OUT_DIR}/obj"
OBJECTS=()
for file in "${ENGINE[@]}"; do
  object="${OUT_DIR}/obj/$(basename "${file}" .c).o"
  # Lower layers choose their own feature macros
  extra=()
  if [[ "${file}" == "${SDK_DIR}"/* ]]; then extra=("${FEATURES[@]}"); fi
  "${CC_BIN}" "${FLAGS[@]}" ${extra[@]+"${extra[@]}"} "${INCLUDES[@]}" -c "${file}" -o "${object}"
  OBJECTS+=("${object}")
done
"${CC_BIN}" "${FLAGS[@]}" -shared "${NAME_FLAG}" "${OBJECTS[@]}" "${LIBRARIES[@]}" -o "${OUT_DIR}/libpudn_sdk.${EXT}"
rm -f "${OUT_DIR}/libpudn_sdk.a"
ar rcs "${OUT_DIR}/libpudn_sdk.a" "${OBJECTS[@]}"
if [[ -f "${SDK_DIR}/src/cli.c" ]]; then
  "${CC_BIN}" "${FLAGS[@]}" "${FEATURES[@]}" "${INCLUDES[@]}" "${SDK_DIR}/src/cli.c" "${SDK_DIR}/src/cli_send.c" "${SDK_DIR}/src/cli_channel.c" "${SDK_DIR}/src/cli_manage.c" "${OUT_DIR}/libpudn_sdk.a" "${LIBRARIES[@]}" -o "${OUT_DIR}/pudn"
fi
rm -rf "${OUT_DIR}/obj"
echo "Built ${OUT_DIR}/libpudn_sdk.${EXT}, libpudn_sdk.a, and pudn"
if [[ -n "${PREFIX:-}" ]]; then
  mkdir -p "${PREFIX}/lib" "${PREFIX}/include" "${PREFIX}/bin"
  install -m 0755 "${OUT_DIR}/libpudn_sdk.${EXT}" "${PREFIX}/lib/"
  install -m 0644 "${OUT_DIR}/libpudn_sdk.a" "${PREFIX}/lib/"
  install -m 0644 "${SDK_DIR}/include/pudn_sdk.h" "${PREFIX}/include/"
  install -m 0755 "${OUT_DIR}/pudn" "${PREFIX}/bin/"
  echo "Installed under ${PREFIX}"
fi
