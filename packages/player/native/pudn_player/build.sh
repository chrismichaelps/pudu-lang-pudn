#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ACCEL_DIR="$(cd "${SCRIPT_DIR}/../../../core/native/pudn_accel" && pwd)"

bash "${ACCEL_DIR}/build.sh"

ARCH_FLAGS=""
if [[ "$(uname -m)" == "arm64" ]]; then
  ARCH_FLAGS="-mcpu=native"
fi

clang -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -fPIC -shared -pthread \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/mp4_probe.c" \
  "${SCRIPT_DIR}/src/media_probe.c" \
  "${SCRIPT_DIR}/src/subtitle.c" \
  "${SCRIPT_DIR}/src/publisher.c" \
  "${SCRIPT_DIR}/src/lan_discovery.c" \
  "${SCRIPT_DIR}/src/secure_wire.c" \
  "${SCRIPT_DIR}/src/wan_relay.c" \
  "${SCRIPT_DIR}/src/stream_engine.c" \
  "${SCRIPT_DIR}/src/peer_wire.c" \
  "${SCRIPT_DIR}/src/http_server.c" \
  "${ACCEL_DIR}/libpudn_accel.dylib" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${SCRIPT_DIR}/libpudn_player.dylib"

clang -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/cli_main.c" \
  "${SCRIPT_DIR}/libpudn_player.dylib" \
  "${ACCEL_DIR}/libpudn_accel.dylib" \
  -Wl,-rpath,"${SCRIPT_DIR}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${SCRIPT_DIR}/pudn_player"

clang -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -pthread \
  -I"${SCRIPT_DIR}/include" \
  -I"${ACCEL_DIR}/include" \
  "${SCRIPT_DIR}/src/node_daemon.c" \
  "${SCRIPT_DIR}/libpudn_player.dylib" \
  "${ACCEL_DIR}/libpudn_accel.dylib" \
  -Wl,-rpath,"${SCRIPT_DIR}" \
  -Wl,-rpath,"${ACCEL_DIR}" \
  -o "${SCRIPT_DIR}/pudn_node"

echo "Built ${SCRIPT_DIR}/libpudn_player.dylib, ${SCRIPT_DIR}/pudn_player, and ${SCRIPT_DIR}/pudn_node"
