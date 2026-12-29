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
DRIP_PID=""
cleanup() {
  [[ -n "$SEED_PID" ]] && kill "$SEED_PID" 2>/dev/null || true
  [[ -n "$DRIP_PID" ]] && kill "$DRIP_PID" 2>/dev/null || true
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

# A peer that answers normally at first, then sends one byte at a time
python3 - "$ROOT/drip.port" <<'PY' &
import os, socket, sys, threading, time
FAST_BYTES = 30000
listener = socket.create_server(("127.0.0.1", 0))
with open(sys.argv[1] + ".new", "w") as f:
    f.write(str(listener.getsockname()[1]))
os.rename(sys.argv[1] + ".new", sys.argv[1])

def up(a, b):
    try:
        while data := a.recv(65536):
            b.sendall(data)
    except OSError:
        pass

def down(a, b):
    sent = 0
    try:
        while data := a.recv(4096):
            if sent < FAST_BYTES:
                b.sendall(data)
                sent += len(data)
                continue
            for i in range(len(data)):
                b.sendall(data[i:i + 1])
                time.sleep(0.2)
    except OSError:
        pass

while True:
    client, _ = listener.accept()
    seed = socket.create_connection(("127.0.0.1", 7821))
    threading.Thread(target=up, args=(client, seed), daemon=True).start()
    threading.Thread(target=down, args=(seed, client), daemon=True).start()
PY
DRIP_PID=$!
for _ in $(seq 1 100); do [[ -s "$ROOT/drip.port" ]] && break; sleep 0.05; done
"$NODE_BIN" sync --data-dir "$ROOT/sync3" --peer-port 7824 --pudn "$ROOT/album.pudn" \
  --peers "127.0.0.1:$(cat "$ROOT/drip.port"),127.0.0.1:7821" --out "$ROOT/copy3" > "$ROOT/sync3.log" 2>&1 &
SYNC_PID=$!
for _ in $(seq 1 600); do kill -0 "$SYNC_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$SYNC_PID" 2>/dev/null; then
  kill "$SYNC_PID"
  cat "$ROOT/sync3.log" >&2
  echo "a peer that barely sends stalled the download" >&2
  exit 1
fi
wait "$SYNC_PID" || { cat "$ROOT/sync3.log" >&2; exit 1; }
diff -r "$ROOT/Album" "$ROOT/copy3"
echo "  [OK] P8-NODE-04: a peer that barely sends costs one block's time limit, not the download"
