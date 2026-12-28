#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# P8 node regressions: failed handshakes must not exhaust connection slots, and
# a folder object must resolve from its link and come back as the same folder.
set -euo pipefail

LAB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NODE_BIN="${LAB_DIR}/../pudn_node"
ROOT="$(mktemp -d /tmp/pudn_p8_node.XXXXXX)"
SEED_PID=""
cleanup() {
  [[ -n "$SEED_PID" ]] && kill "$SEED_PID" 2>/dev/null || true
  wait 2>/dev/null || true
  rm -rf "$ROOT"
}
trap cleanup EXIT

mkdir -p "$ROOT/Album/disc two"
head -c 70000 /dev/urandom > "$ROOT/Album/01 first.bin"
head -c 90001 /dev/urandom > "$ROOT/Album/disc two/02.bin"
: > "$ROOT/Album/empty.txt"

"$NODE_BIN" seed --data-dir "$ROOT/seed" --peer-port 7821 --input "$ROOT/Album" --out-pudn "$ROOT/album.pudn" > "$ROOT/seed.log" 2>&1 &
SEED_PID=$!
for _ in $(seq 1 100); do grep -q "SHARE LINK" "$ROOT/seed.log" && break; sleep 0.05; done
LINK="$(sed -n 's/.*SHARE LINK: //p' "$ROOT/seed.log")"

python3 - <<'PY'
import socket
for _ in range(80):
    s = socket.create_connection(("127.0.0.1", 7821), 2)
    s.sendall(b"X" * 40)
    s.settimeout(2)
    try:
        while s.recv(64):
            pass
    except OSError:
        pass
    s.close()
PY

"$NODE_BIN" sync --data-dir "$ROOT/sync" --peer-port 7822 --uri "$LINK" --out "$ROOT/copy" > "$ROOT/sync.log" 2>&1
diff -r "$ROOT/Album" "$ROOT/copy"
echo "  [OK] P8-NODE-01: node still serves after 80 failed handshakes"
echo "  [OK] P8-NODE-02: folder object resolved from its link and restored bit-exact"

TAMPERED="${LINK/&meta=????/&meta=0000}"
if "$NODE_BIN" sync --data-dir "$ROOT/sync2" --peer-port 7823 --uri "$TAMPERED" --out "$ROOT/copy2" > /dev/null 2>&1; then
  echo "metadata mismatch was accepted" >&2
  exit 1
fi
echo "  [OK] P8-NODE-03: descriptor that does not match the link's meta digest is refused"
