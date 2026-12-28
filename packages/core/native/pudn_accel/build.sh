#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Cross-platform C11 build script for libpudn_accel (macOS .dylib / Linux .so).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OS="$(uname -s)"
EXT="so"
if [[ "${OS}" == "Darwin" ]]; then
  EXT="dylib"
fi
OUT="${SCRIPT_DIR}/libpudn_accel.${EXT}"

ARCH_FLAGS=""
if [[ "${OS}" == "Darwin" && "$(uname -m)" == "arm64" ]]; then
  ARCH_FLAGS="-mcpu=native"
fi

CC_BIN="${CC:-clang}"
"${CC_BIN}" -std=c11 -O3 ${ARCH_FLAGS} -Wall -Wextra -Werror -fPIC -shared \
  -I"${SCRIPT_DIR}/include" \
  "${SCRIPT_DIR}/src/core/staging.c" \
  "${SCRIPT_DIR}/src/core/hw_probe.c" \
  "${SCRIPT_DIR}/src/chunking/fastcdc.c" \
  "${SCRIPT_DIR}/src/crypto/sha256.c" \
  "${SCRIPT_DIR}/src/crypto/envelope.c" \
  "${SCRIPT_DIR}/src/crypto/aead.c" \
  "${SCRIPT_DIR}/src/crypto/curve25519.c" \
  "${SCRIPT_DIR}/src/coding/erasure.c" \
  "${SCRIPT_DIR}/src/coding/reed_solomon.c" \
  "${SCRIPT_DIR}/src/compression/lz_codec.c" \
  "${SCRIPT_DIR}/src/geo/haversine.c" \
  "${SCRIPT_DIR}/src/sync/bloom.c" \
  "${SCRIPT_DIR}/src/sync/custody.c" \
  -lm \
  -o "${OUT}"

echo "Built ${OUT} (${ARCH_FLAGS:-portable})"
