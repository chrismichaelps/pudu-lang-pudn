#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Holds the engine and the JavaScript SDK to the published vectors, then has each
# exchange an object both ways with the peer written from the specification.
# Build packages/sdk/native/pudn_sdk first.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PACKAGES="$(dirname "${HERE}")"
SDK="${PACKAGES}/sdk/native/pudn_sdk"
JS="${PACKAGES}/sdk/js"
PUDN="${SDK}/pudn"
WORK="$(mktemp -d)"
PEER_PID=""
export PUDN_HOME="${WORK}/home" PUDN_DOWNLOADS="${WORK}/downloads" PUDN_LOCAL_ONLY=1 PUDN_NO_DISCOVERY=1

cleanup() {
  "${PUDN}" stop >/dev/null 2>&1 || true
  if [[ -n "${PEER_PID}" ]]; then kill "${PEER_PID}" 2>/dev/null || true; fi
  wait 2>/dev/null || true
  rm -rf "${WORK}"
}
trap cleanup EXIT

python3 -B "${HERE}/vectors.py" --check

FEATURE="-D_GNU_SOURCE"
LIBRARIES=(-lm -ldl)
if [[ "$(uname -s)" == "Darwin" ]]; then
  FEATURE="-D_DARWIN_C_SOURCE"
  LIBRARIES=(-lm)
fi
"${CC:-clang}" -std=c11 -O1 -Wall -Wextra -Werror -pthread "${FEATURE}" \
  -I"${SDK}/include" -I"${SDK}/src" -I"${PACKAGES}/player/native/pudn_player/include" -I"${PACKAGES}/core/native/pudn_accel/include" \
  "${HERE}/check_engine.c" "${SDK}/libpudn_sdk.a" "${LIBRARIES[@]}" -o "${WORK}/check_engine"
"${WORK}/check_engine" "${HERE}/vectors.json"

if command -v node >/dev/null; then
  (cd "${JS}" && node --test test/conformance/*.test.js > "${WORK}/js.log" 2>&1) || { cat "${WORK}/js.log"; exit 1; }
  echo "  [OK] the JavaScript SDK agrees with the vectors"
fi

head -c 700000 /dev/urandom > "${WORK}/from engine.bin"
head -c 300001 /dev/urandom > "${WORK}/from peer.bin"
mkdir "${WORK}/got"

LINK="$("${PUDN}" share "${WORK}/from engine.bin" 2>/dev/null | grep -o 'pudn://[^ ]*' | head -1)"
python3 -B "${HERE}/peer.py" get "${LINK}" "${WORK}/got" > /dev/null
cmp "${WORK}/from engine.bin" "${WORK}/got/from engine.bin"
echo "  [OK] the peer from the specification downloads from the engine"

"${PUDN}" create "${WORK}/from peer.bin" -o "${WORK}/peer.pudn" > "${WORK}/link"
PORT="$(python3 -c 'import socket; s = socket.create_server(("127.0.0.1", 0)); print(s.getsockname()[1])')"
python3 -B "${HERE}/peer.py" serve "${WORK}/peer.pudn" "${WORK}/from peer.bin" "${PORT}" > "${WORK}/serve.log" &
PEER_PID=$!
for _ in $(seq 100); do
  if grep -q serving "${WORK}/serve.log"; then break; fi
  sleep 0.05
done
LINK="$(grep -o 'pudn://[^ ]*' "${WORK}/link" | head -1)&peer=127.0.0.1:${PORT}"
"${PUDN}" get "${LINK}" --detach > /dev/null 2>&1
for _ in $(seq 200); do
  if cmp -s "${WORK}/from peer.bin" "${WORK}/downloads/from peer.bin"; then break; fi
  sleep 0.1
done
cmp "${WORK}/from peer.bin" "${WORK}/downloads/from peer.bin"
echo "  [OK] the engine downloads from the peer from the specification"

if command -v node >/dev/null; then
  node "${JS}/examples/peer-download.js" "${LINK}" "${WORK}/js" > /dev/null
  cmp "${WORK}/from peer.bin" "${WORK}/js/from peer.bin"
  echo "  [OK] the JavaScript peer downloads from the peer from the specification"
fi
