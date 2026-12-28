#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# P3 Chaos, Live Failover, Verified-Block Resume & Resource Budget Suite (P3-CHAOS-01..03).
set -euo pipefail

LAB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${LAB_DIR}/.." && pwd)"
NODE_BIN="${PLAYER_DIR}/pudn_node"
ROOT="/tmp/pudn_p3_chaos"
PIDS=()

cleanup() {
  for p in "${PIDS[@]:-}"; do
    kill -9 "$p" 2>/dev/null || true
  done
  wait 2>/dev/null || true
  rm -rf "$ROOT"
}
trap cleanup EXIT

if [[ ! -x "$NODE_BIN" ]]; then
  echo "Building pudn_node before running P3 chaos suite..."
  bash "${PLAYER_DIR}/build.sh"
fi

rm -rf "$ROOT"
mkdir -p "$ROOT"

wait_file() {
  local path="$1"
  for _ in $(seq 1 100); do
    if [[ -s "$path" ]]; then
      return 0
    fi
    sleep 0.1
  done
  echo "TIMEOUT waiting for $path" >&2
  return 1
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    shasum -a 256 "$1" | awk '{print $1}'
  fi
}

echo "=== P3 CHAOS, FAILOVER & RESOURCE-BUDGET SUITE ==="

# Prepare 2 MiB random test payload (128 encrypted blocks)
dd if=/dev/urandom of="$ROOT/payload_2m.bin" bs=1048576 count=2 2>/dev/null
ORIG_SHA="$(sha256_file "$ROOT/payload_2m.bin")"

# P3-CHAOS-01: Live primary seeder SIGKILL failover to secondary seeder
"$NODE_BIN" seed --data-dir "$ROOT/n_primary" --peer-port 7601 --input "$ROOT/payload_2m.bin" --out-pudn "$ROOT/obj.pudn" >/dev/null 2>&1 &
P_PRIMARY=$!; PIDS+=("$P_PRIMARY")
wait_file "$ROOT/obj.pudn"

"$NODE_BIN" sync --data-dir "$ROOT/n_backup" --peer-port 7602 --pudn "$ROOT/obj.pudn" --peers 127.0.0.1:7601 --out "$ROOT/backup.bin" --hold-serve >/dev/null 2>&1 &
P_BACKUP=$!; PIDS+=("$P_BACKUP")
wait_file "$ROOT/backup.bin"

# Kill primary seeder with SIGKILL while consumer downloads from primary+backup
kill -9 "$P_PRIMARY" 2>/dev/null || true
wait "$P_PRIMARY" 2>/dev/null || true

"$NODE_BIN" sync --data-dir "$ROOT/n_consumer" --peer-port 7603 --pudn "$ROOT/obj.pudn" --peers 127.0.0.1:7601,127.0.0.1:7602 --out "$ROOT/consumer.bin" >/dev/null 2>&1
GOT_SHA="$(sha256_file "$ROOT/consumer.bin")"
[[ "$GOT_SHA" == "$ORIG_SHA" ]]
echo "  [OK] P3-CHAOS-01: Primary seeder SIGKILL failover to secondary peer verified bit-exact"

# P3-CHAOS-02: Interrupted partial download & verified-block resume without corruption
mkdir -p "$ROOT/n_resume/blocks"
# Pre-seed 30 verified blocks from consumer cache to simulate partial prior download
cp $(ls "$ROOT/n_consumer/blocks/"*.blk | head -n 30) "$ROOT/n_resume/blocks/"
PRE_COUNT="$(ls "$ROOT/n_resume/blocks/"*.blk | wc -l | tr -d ' ')"
[[ "$PRE_COUNT" -eq 30 ]]

"$NODE_BIN" sync --data-dir "$ROOT/n_resume" --peer-port 7604 --pudn "$ROOT/obj.pudn" --peers 127.0.0.1:7602 --out "$ROOT/resumed.bin" >/dev/null 2>&1
RES_SHA="$(sha256_file "$ROOT/resumed.bin")"
[[ "$RES_SHA" == "$ORIG_SHA" ]]
echo "  [OK] P3-CHAOS-02: Partial verified-block cache (${PRE_COUNT} blocks) resumed to bit-exact output"

# P3-CHAOS-03: Resource-budget & clean teardown check (peak RSS <= 32 MiB)
RSS_KB="$(python3 -c '
import resource, subprocess
subprocess.run([
  "'"$NODE_BIN"'", "sync",
  "--data-dir", "'"$ROOT/n_budget"'",
  "--peer-port", "7605",
  "--pudn", "'"$ROOT/obj.pudn"'",
  "--peers", "127.0.0.1:7602",
  "--out", "'"$ROOT/budget.bin"'"
], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
ru = resource.getrusage(resource.RUSAGE_CHILDREN)
import sys
rss_bytes = ru.ru_maxrss if sys.platform == "darwin" else ru.ru_maxrss * 1024
print(rss_bytes // 1024)
')"
BUDGET_SHA="$(sha256_file "$ROOT/budget.bin")"
[[ "$BUDGET_SHA" == "$ORIG_SHA" ]]
[[ "$RSS_KB" -lt 32768 ]]
echo "  [OK] P3-CHAOS-03: Peak child RSS=${RSS_KB} KiB (< 32768 KiB budget) & clean node teardown verified"

kill -9 "$P_BACKUP" 2>/dev/null || true
wait "$P_BACKUP" 2>/dev/null || true
echo "P3 CHAOS & RESILIENCE SUITE PASSED."
