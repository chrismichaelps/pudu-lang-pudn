#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Cross-platform C11 build script for libpudn_player, pudn_player, and pudn_node.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ACCEL_DIR="$(cd "${SCRIPT_DIR}/../../../core/native/pudn_accel" && pwd)"
OS="$(uname -s)"
EXT="so"
if [[ "${OS}" == "Darwin" ]]; then
  EXT="dylib"
fi

bash "${ACCEL_DIR}/build.sh"

ARCH_FLAGS=""
if [[ "${OS}" == "Darwin" && "$(uname -m)" == "arm64" ]]; then
  ARCH_FLAGS="-mcpu=native"
fi

CC_BIN="${CC:-clang}"
"${CC_BIN}" -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -fPIC -shared -pthread \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/json_doc.c" \
  "${SCRIPT_DIR}/src/descriptor.c" \
  "${SCRIPT_DIR}/src/link.c" \
  "${SCRIPT_DIR}/src/net.c" \
  "${SCRIPT_DIR}/src/mp4_probe.c" \
  "${SCRIPT_DIR}/src/media_probe.c" \
  "${SCRIPT_DIR}/src/subtitle.c" \
  "${SCRIPT_DIR}/src/publisher.c" \
  "${SCRIPT_DIR}/src/lan_discovery.c" \
  "${SCRIPT_DIR}/src/secure_wire.c" \
  "${SCRIPT_DIR}/src/wan_relay.c" \
  "${SCRIPT_DIR}/src/stream_engine.c" \
  "${SCRIPT_DIR}/src/peer_wire.c" \
  "${SCRIPT_DIR}/src/http_core.c" \
  "${SCRIPT_DIR}/src/http_server.c" \
  "${ACCEL_DIR}/libpudn_accel.${EXT}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -lm \
  -o "${SCRIPT_DIR}/libpudn_player.${EXT}"

"${CC_BIN}" -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -pthread \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/cli_main.c" \
  "${SCRIPT_DIR}/libpudn_player.${EXT}" \
  "${ACCEL_DIR}/libpudn_accel.${EXT}" \
  -Wl,-rpath,"${SCRIPT_DIR}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${SCRIPT_DIR}/pudn_player"

"${CC_BIN}" -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -pthread \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/node_daemon.c" \
  "${SCRIPT_DIR}/libpudn_player.${EXT}" \
  "${ACCEL_DIR}/libpudn_accel.${EXT}" \
  -Wl,-rpath,"${SCRIPT_DIR}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${SCRIPT_DIR}/pudn_node"

echo "Built ${SCRIPT_DIR}/libpudn_player.${EXT}, ${SCRIPT_DIR}/pudn_player, and ${SCRIPT_DIR}/pudn_node"
