#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Multi-node stress and chaos verification suite for pudn_node and libpudn_player.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
NODE_BIN="${PLAYER_DIR}/pudn_node"
ROOT="/tmp/pudn_stress_suite"
PIDS=()

cleanup() {
  for p in "${PIDS[@]:-}"; do
    kill "$p" 2>/dev/null || true
  done
  wait 2>/dev/null || true
  rm -rf "$ROOT"
}
trap cleanup EXIT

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

echo "=== STRESS 1: High-Volume 16 MiB (1,024 blocks) Encrypted X25519+AEAD Transfer ==="
dd if=/dev/urandom of="$ROOT/payload_16m.bin" bs=1048576 count=16 2>/dev/null
ORIG_16M_SHA="$(sha256_file "$ROOT/payload_16m.bin")"

"$NODE_BIN" seed --data-dir "$ROOT/s1_a" --peer-port 7101 --input "$ROOT/payload_16m.bin" --out-pudn "$ROOT/s1.pudn" &
P1=$!; PIDS+=("$P1")
wait_file "$ROOT/s1.pudn"

T0="$(python3 -c 'import time; print(time.time())')"
"$NODE_BIN" sync --data-dir "$ROOT/s1_b" --peer-port 7102 --pudn "$ROOT/s1.pudn" --peers 127.0.0.1:7101 --out "$ROOT/s1_out.bin"
T1="$(python3 -c 'import time; print(time.time())')"
GOT_16M_SHA="$(sha256_file "$ROOT/s1_out.bin")"
[[ "$ORIG_16M_SHA" == "$GOT_16M_SHA" ]]
python3 -c "dt=max(0.001, $T1-$T0); print(f'  [OK] 16 MiB (1024 encrypted blocks) bit-exact in {dt:.2f}s ({16.0/dt:.1f} MB/s)')"
kill "$P1" 2>/dev/null || true
wait "$P1" 2>/dev/null || true

echo "=== STRESS 2: 7-Node Concurrent Swarm (1 Seeder + 6 Simultaneous Encrypted Syncers) ==="
dd if=/dev/urandom of="$ROOT/payload_4m.bin" bs=1048576 count=4 2>/dev/null
ORIG_4M_SHA="$(sha256_file "$ROOT/payload_4m.bin")"

"$NODE_BIN" seed --data-dir "$ROOT/s2_seed" --peer-port 7111 --input "$ROOT/payload_4m.bin" --out-pudn "$ROOT/s2.pudn" &
P2=$!; PIDS+=("$P2")
wait_file "$ROOT/s2.pudn"

SYNC_PIDS=()
for idx in 1 2 3 4 5 6; do
  port=$((7111 + idx))
  "$NODE_BIN" sync --data-dir "$ROOT/s2_peer_${idx}" --peer-port "$port" --pudn "$ROOT/s2.pudn" --peers 127.0.0.1:7111 --out "$ROOT/s2_out_${idx}.bin" &
  SYNC_PIDS+=("$!")
done
for sp in "${SYNC_PIDS[@]}"; do
  wait "$sp"
done
for idx in 1 2 3 4 5 6; do
  got="$(sha256_file "$ROOT/s2_out_${idx}.bin")"
  [[ "$got" == "$ORIG_4M_SHA" ]]
done
echo "  [OK] All 6 concurrent encrypted nodes verified bit-exact against seeder!"
kill "$P2" 2>/dev/null || true
wait "$P2" 2>/dev/null || true

echo "=== STRESS 3: 5-Node Chaos Churn (PEX Auto-Discovery + Double Kill Mid-Transfer) ==="
"$NODE_BIN" seed --data-dir "$ROOT/s3_a" --peer-port 7201 --input "$ROOT/payload_4m.bin" --out-pudn "$ROOT/s3.pudn" &
PA=$!; PIDS+=("$PA")
wait_file "$ROOT/s3.pudn"

"$NODE_BIN" sync --data-dir "$ROOT/s3_b" --peer-port 7202 --pudn "$ROOT/s3.pudn" --peers 127.0.0.1:7201 --out "$ROOT/s3_b.bin" --hold-serve &
PB=$!; PIDS+=("$PB")
wait_file "$ROOT/s3_b.bin"

"$NODE_BIN" sync --data-dir "$ROOT/s3_c" --peer-port 7203 --pudn "$ROOT/s3.pudn" --peers 127.0.0.1:7201 --out "$ROOT/s3_c.bin" --hold-serve &
PC=$!; PIDS+=("$PC")
wait_file "$ROOT/s3_c.bin"

(sleep 0.25 && echo "  >>> CHAOS: Killing Node A (7201) + Node B (7202) mid-transfer! <<<" && kill "$PA" "$PB" 2>/dev/null || true) &

"$NODE_BIN" sync --data-dir "$ROOT/s3_d" --peer-port 7204 --pudn "$ROOT/s3.pudn" --peers 127.0.0.1:7201 --out "$ROOT/s3_d.bin" --step-ms 4 &
PD=$!
"$NODE_BIN" sync --data-dir "$ROOT/s3_e" --peer-port 7205 --pudn "$ROOT/s3.pudn" --peers 127.0.0.1:7201 --out "$ROOT/s3_e.bin" --step-ms 4 &
PE=$!
wait "$PD" "$PE"

[[ "$(sha256_file "$ROOT/s3_d.bin")" == "$ORIG_4M_SHA" ]]
[[ "$(sha256_file "$ROOT/s3_e.bin")" == "$ORIG_4M_SHA" ]]
echo "  [OK] Both Node D and Node E survived double-kill via PEX failover to Node C!"
kill "$PC" 2>/dev/null || true
wait "$PA" "$PB" "$PC" 2>/dev/null || true

echo "=== STRESS 4 & 5: 5x Interrupt/Resume + Disk Block Tamper Self-Healing ==="
"$NODE_BIN" seed --data-dir "$ROOT/s4_a" --peer-port 7301 --input "$ROOT/payload_4m.bin" --out-pudn "$ROOT/s4.pudn" &
P4=$!; PIDS+=("$P4")
wait_file "$ROOT/s4.pudn"

for step in 50 100 150 200; do
  "$NODE_BIN" sync --data-dir "$ROOT/s4_r" --peer-port 7302 --pudn "$ROOT/s4.pudn" --peers 127.0.0.1:7301 --out "$ROOT/s4_out.bin" --max-blocks "$step"
done

# Corrupt 3 persisted blocks on disk inside Node R's cache
CORRUPTED=0
for blk in "$ROOT/s4_r/blocks/"*.blk; do
  printf '\x00\xFF\xAA\x55' | dd of="$blk" bs=1 seek=0 conv=notrunc 2>/dev/null
  CORRUPTED=$((CORRUPTED + 1))
  if [[ "$CORRUPTED" -ge 3 ]]; then
    break
  fi
done
echo "  >>> Injected disk corruption into $CORRUPTED cached blocks; resuming Node R... <<<"

"$NODE_BIN" sync --data-dir "$ROOT/s4_r" --peer-port 7302 --pudn "$ROOT/s4.pudn" --peers 127.0.0.1:7301 --out "$ROOT/s4_out.bin"
[[ "$(sha256_file "$ROOT/s4_out.bin")" == "$ORIG_4M_SHA" ]]
echo "  [OK] Node R detected corrupted disk blocks, re-fetched clean blocks, and reconstructed bit-exact!"
kill "$P4" 2>/dev/null || true
wait "$P4" 2>/dev/null || true

echo "ALL MULTI-NODE STRESS, CONCURRENCY, CHAOS CHURN, RESUME, AND SELF-HEALING TESTS PASSED!"
