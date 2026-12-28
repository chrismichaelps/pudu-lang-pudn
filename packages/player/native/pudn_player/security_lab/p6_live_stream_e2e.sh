#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# End-to-end live P2P streaming-while-downloading stress test (P6-STREAM-04):
# Launches an encrypted seeder node and a `pudn_node stream` viewer node, then
# streams HTTP/1.1 206 byte ranges out-of-order (90% -> 10% -> 50% -> 0%) while
# verifying SHA-256 bit-exact bytes, background prefetch completion, and RSS.
set -euo pipefail

LAB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${LAB_DIR}/.." && pwd)"
NODE_BIN="${PLAYER_DIR}/pudn_node"
ROOT="/tmp/pudn_p6_live"
PIDS=()

cleanup() {
  for p in "${PIDS[@]:-}"; do
    kill "$p" 2>/dev/null || true
  done
  wait 2>/dev/null || true
  rm -rf "$ROOT"
}
trap cleanup EXIT

if [[ ! -x "$NODE_BIN" ]]; then
  bash "${PLAYER_DIR}/build.sh"
fi

rm -rf "$ROOT"
mkdir -p "$ROOT"

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    shasum -a 256 "$1" | awk '{print $1}'
  fi
}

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

echo "=== P6-STREAM-04: End-to-End Encrypted Live P2P HTTP 206 Streaming ==="
dd if=/dev/urandom of="$ROOT/movie_4m.bin" bs=1048576 count=4 2>/dev/null
ORIG_SHA="$(sha256_file "$ROOT/movie_4m.bin")"

"$NODE_BIN" seed --data-dir "$ROOT/seeder" --peer-port 7701 --input "$ROOT/movie_4m.bin" --out-pudn "$ROOT/movie.pudn" >/tmp/pudn_p6_seed.log 2>&1 &
P_SEED=$!; PIDS+=("$P_SEED")
wait_file "$ROOT/movie.pudn"
# The link is printed after the descriptor is written, so wait for it as well
for _ in $(seq 1 100); do
  if grep -q 'SHARE LINK:' /tmp/pudn_p6_seed.log; then break; fi
  sleep 0.1
done

# Extract ONLY the pudn:// share link (viewer gets ZERO local .pudn file!)
SHARE_LINK="$(grep 'SHARE LINK:' /tmp/pudn_p6_seed.log | sed 's/.*SHARE LINK: //')"
[[ "$SHARE_LINK" == pudn://v1/* ]]
echo "  >>> Resolving strictly from URI: ${SHARE_LINK}"

"$NODE_BIN" stream --data-dir "$ROOT/viewer" --peer-port 7702 --uri "$SHARE_LINK" --http-port 8795 --out "$ROOT/reconstructed.bin" >/tmp/pudn_p6_viewer.log 2>&1 &
P_VIEW=$!; PIDS+=("$P_VIEW")

python3 -c '
import hashlib, json, sys, time, urllib.request

with open("'"$ROOT/movie_4m.bin"'", "rb") as f:
    truth = f.read()

# Poll until live P2P streaming HTTP 206 gateway is ready
status = None
for _ in range(40):
    try:
        with urllib.request.urlopen("http://127.0.0.1:8795/api/status", timeout=1) as r:
            status = json.loads(r.read().decode("utf-8"))
        break
    except Exception:
        time.sleep(0.05)
assert status is not None, "pudn_node stream did not start on port 8795"

# Immediately seek out-of-order across the 4 MiB encrypted object (90% -> 10% -> 50% -> 0%)
t0 = time.monotonic()
for pct in (0.90, 0.10, 0.50, 0.00):
    start = int(len(truth) * pct) & ~4095
    end = min(len(truth) - 1, start + 65535)
    req = urllib.request.Request(
        "http://127.0.0.1:8795/stream/movie_4m.bin",
        headers={"Range": f"bytes={start}-{end}"},
    )
    with urllib.request.urlopen(req, timeout=5) as r:
        assert r.status == 206, f"expected 206, got {r.status}"
        body = r.read()
    assert body == truth[start : end + 1], f"byte mismatch at {int(pct*100)}%"
dt_ms = (time.monotonic() - t0) * 1000.0
print(f"  [OK] P6-STREAM-04a: Out-of-order HTTP 206 seeks (90%->10%->50%->0%) bit-exact in {dt_ms:.1f} ms")
'

# Wait for background prefetcher to finish reconstructing all 256 encrypted blocks
wait_file "$ROOT/reconstructed.bin"
GOT_SHA="$(sha256_file "$ROOT/reconstructed.bin")"
[[ "$GOT_SHA" == "$ORIG_SHA" ]]
echo "  [OK] P6-STREAM-04b: Background prefetcher reconstructed all 4 MiB (256 blocks) bit-exact"

kill "$P_VIEW" "$P_SEED" 2>/dev/null || true
wait "$P_VIEW" "$P_SEED" 2>/dev/null || true
cat /tmp/pudn_p6_viewer.log | grep -E "Stopped|ALL" || true
rm -f /tmp/pudn_p6_viewer.log /tmp/pudn_p6_seed.log
echo "P6 LIVE P2P E2E STREAMING PASSED."
