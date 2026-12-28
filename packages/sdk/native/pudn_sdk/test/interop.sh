#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# The session tool and the standalone node must exchange objects both ways.
# Build both first.
set -euo pipefail

SDK_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PUDN="${SDK_DIR}/pudn"
NODE_BIN="${SDK_DIR}/../../../player/native/pudn_player/pudn_node"
WORK="$(mktemp -d)"
SEED_PID=""
export PUDN_HOME="${WORK}/home" PUDN_DOWNLOADS="${WORK}/downloads" PUDN_LOCAL_ONLY=1 PUDN_NO_DISCOVERY=1

cleanup() {
  "${PUDN}" stop >/dev/null 2>&1 || true
  if [[ -n "${SEED_PID}" ]]; then kill "${SEED_PID}" 2>/dev/null || true; fi
  wait 2>/dev/null || true
  rm -rf "${WORK}"
}
trap cleanup EXIT

make_album() {
  mkdir -p "$1/disc two"
  head -c 70000 /dev/urandom > "$1/01 first.bin"
  head -c 90001 /dev/urandom > "$1/disc two/02.bin"
  : > "$1/empty.txt"
}
make_album "${WORK}/From Node"
make_album "${WORK}/From Session"

"${NODE_BIN}" seed --data-dir "${WORK}/seed" --peer-port 7831 --input "${WORK}/From Node" \
  --out-pudn "${WORK}/node.pudn" > "${WORK}/seed.log" 2>&1 &
SEED_PID=$!
for _ in $(seq 100); do
  if grep -q "SHARE LINK" "${WORK}/seed.log"; then break; fi
  sleep 0.05
done
LINK="$(sed -n 's/.*SHARE LINK: //p' "${WORK}/seed.log")"
"${PUDN}" get "${LINK}" --to "${WORK}/downloads" --detach > "${WORK}/get.log" 2>&1
for _ in $(seq 100); do
  if diff -r "${WORK}/From Node" "${WORK}/downloads/From Node" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
diff -r "${WORK}/From Node" "${WORK}/downloads/From Node"
echo "  [OK] a session downloads from a standalone node"

LINK="$("${PUDN}" share "${WORK}/From Session" 2>/dev/null | grep -o 'pudn://[^ ]*' | head -1)"
"${NODE_BIN}" sync --data-dir "${WORK}/sync" --peer-port 7832 --uri "${LINK}" --out "${WORK}/copy" > "${WORK}/sync.log" 2>&1
diff -r "${WORK}/From Session" "${WORK}/copy"
echo "  [OK] a standalone node downloads from a session"
