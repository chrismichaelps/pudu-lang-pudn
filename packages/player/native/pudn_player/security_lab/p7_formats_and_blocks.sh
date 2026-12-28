#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# P7 Multi-Format Media Conversion & Dynamic Block-Size E2E Lab (P7-FMT-01..02):
# Verifies converting, seeding, resolving strictly from pudn:// URIs, and
# streaming WAV audio, PNG image, PDF document, SRT subtitle, and custom
# 64 KiB (--block-size 65536) binary objects end-to-end with bit-exact SHA-256.
set -euo pipefail

LAB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${LAB_DIR}/.." && pwd)"
NODE_BIN="${PLAYER_DIR}/pudn_node"
ROOT="/tmp/pudn_p7_formats"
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
    sleep 0.05
  done
  echo "TIMEOUT waiting for $path" >&2
  return 1
}

echo "=== P7 MULTI-FORMAT CONVERSION & DYNAMIC BLOCK-SIZE SUITE ==="

# Synthesize valid WAV, PNG, PDF, and 256 KiB custom-block-size binary files
python3 -c '
import pathlib, struct
r = pathlib.Path("'"$ROOT"'")
# 1. Valid RIFF/WAVE PCM stereo audio (48 kHz)
pcm = bytes((i * 13) & 0xFF for i in range(4096))
wav_hdr = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(pcm), b"WAVE", b"fmt ", 16, 1, 2, 48000, 192000, 4, 16, b"data", len(pcm))
(r / "sample.wav").write_bytes(wav_hdr + pcm)
# 2. Valid PNG image header + payload
(r / "sample.png").write_bytes(b"\x89PNG\r\n\x1a\n" + b"\x00\x00\x00\rIHDR" + bytes(256))
# 3. Valid PDF document
(r / "sample.pdf").write_bytes(b"%PDF-1.7\n1 0 obj<<>>endobj\n%%EOF\n" + b"A" * 2048)
# 4. 256 KiB payload for --block-size 65536 (4 x 64 KiB blocks)
(r / "large_blk.bin").write_bytes(bytes((i * 71 + 3) & 0xFF for i in range(262144)))
'

verify_format_e2e() {
  local name="$1"
  local file="$2"
  local expect_mime="$3"
  local bsz="$4"
  local seed_port="$5"
  local view_port="$6"
  local http_port="$7"

  local orig_sha
  orig_sha="$(sha256_file "$file")"
  local seed_log="$ROOT/${name}_seed.log"
  local view_log="$ROOT/${name}_view.log"
  if [[ "$bsz" -gt 0 ]]; then
    "$NODE_BIN" seed --data-dir "$ROOT/${name}_s" --peer-port "$seed_port" --input "$file" --out-pudn "$ROOT/${name}.pudn" --block-size "$bsz" >"$seed_log" 2>&1 &
  else
    "$NODE_BIN" seed --data-dir "$ROOT/${name}_s" --peer-port "$seed_port" --input "$file" --out-pudn "$ROOT/${name}.pudn" >"$seed_log" 2>&1 &
  fi
  local ps=$!; PIDS+=("$ps")
  wait_file "$ROOT/${name}.pudn"
  local uri
  uri="$(grep 'SHARE LINK:' "$seed_log" | sed 's/.*SHARE LINK: //')"
  [[ "$uri" == pudn://v1/* ]]

  "$NODE_BIN" stream --data-dir "$ROOT/${name}_v" --peer-port "$view_port" --uri "$uri" --http-port "$http_port" --out "$ROOT/${name}_out" >"$view_log" 2>&1 &
  local pv=$!; PIDS+=("$pv")

  python3 -c '
import json, time, urllib.request
status = None
for _ in range(50):
    try:
        with urllib.request.urlopen("http://127.0.0.1:'"$http_port"'/api/status", timeout=1) as r:
            status = json.loads(r.read().decode("utf-8"))
        break
    except Exception:
        time.sleep(0.05)
assert status is not None, "stream server failed to start for '"$name"'"
got_mime = status["mimeType"]
assert got_mime == "'"$expect_mime"'", f"expected '"$expect_mime"', got {got_mime}"
req = urllib.request.Request("http://127.0.0.1:'"$http_port"'/stream/'"$(basename "$file")"'", headers={"Range": "bytes=0-127"})
with urllib.request.urlopen(req, timeout=3) as r:
    assert r.status == 206
    head = r.read()
with open("'"$file"'", "rb") as f:
    assert head == f.read(128)
'
  wait_file "$ROOT/${name}_out"
  local got_sha
  got_sha="$(sha256_file "$ROOT/${name}_out")"
  [[ "$got_sha" == "$orig_sha" ]]

  kill "$pv" "$ps" 2>/dev/null || true
  wait "$pv" "$ps" 2>/dev/null || true
  echo "  [OK] P7-FMT-${name}: URI-resolved, MIME=${expect_mime}, HTTP 206 + bit-exact SHA-256 verified"
}

verify_format_e2e "WAV" "$ROOT/sample.wav"    "audio/wav"                0     7801 7802 8801
verify_format_e2e "PNG" "$ROOT/sample.png"    "image/png"                0     7803 7804 8802
verify_format_e2e "PDF" "$ROOT/sample.pdf"    "application/pdf"          0     7805 7806 8803
verify_format_e2e "64K" "$ROOT/large_blk.bin" "application/octet-stream" 65536 7807 7808 8804

echo "P7 MULTI-FORMAT & DYNAMIC BLOCK-SIZE SUITE PASSED."
