#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Automated PUDN Security Lab runner: P0/P1 suites under strict UBSan (+ TSan when host runtime supports it).
set -euo pipefail

LAB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLAYER_DIR="$(cd "${LAB_DIR}/.." && pwd)"
ACCEL_DIR="$(cd "${PLAYER_DIR}/../../../core/native/pudn_accel" && pwd)"

SOURCES=(
  "${ACCEL_DIR}/src/core/staging.c"
  "${ACCEL_DIR}/src/core/hw_probe.c"
  "${ACCEL_DIR}/src/chunking/fastcdc.c"
  "${ACCEL_DIR}/src/crypto/sha256.c"
  "${ACCEL_DIR}/src/crypto/envelope.c"
  "${ACCEL_DIR}/src/crypto/aead.c"
  "${ACCEL_DIR}/src/crypto/curve25519.c"
  "${ACCEL_DIR}/src/coding/erasure.c"
  "${ACCEL_DIR}/src/coding/reed_solomon.c"
  "${ACCEL_DIR}/src/compression/lz_codec.c"
  "${ACCEL_DIR}/src/geo/haversine.c"
  "${ACCEL_DIR}/src/sync/bloom.c"
  "${ACCEL_DIR}/src/sync/custody.c"
  "${PLAYER_DIR}/src/json_doc.c"
  "${PLAYER_DIR}/src/descriptor.c"
  "${PLAYER_DIR}/src/link.c"
  "${PLAYER_DIR}/src/net.c"
  "${PLAYER_DIR}/src/mp4_probe.c"
  "${PLAYER_DIR}/src/media_probe.c"
  "${PLAYER_DIR}/src/subtitle.c"
  "${PLAYER_DIR}/src/publisher.c"
  "${PLAYER_DIR}/src/lan_discovery.c"
  "${PLAYER_DIR}/src/secure_wire.c"
  "${PLAYER_DIR}/src/wan_relay.c"
  "${PLAYER_DIR}/src/stream_engine.c"
  "${PLAYER_DIR}/src/peer_wire.c"
  "${PLAYER_DIR}/src/http_core.c"
  "${PLAYER_DIR}/src/http_server.c"
)

run_suite() {
  local name="$1"
  local src="$2"
  local san="$3"
  local bin="/tmp/pudn_lab_${name}_${san}"
  echo "--- [${san}] ${name} ---"
  clang -std=c11 -O1 -g -fsanitize="${san}" -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -Wall -Wextra -Werror -pthread \
    -I"${ACCEL_DIR}/include" -I"${PLAYER_DIR}/include" \
    "${SOURCES[@]}" "${src}" -lm -o "${bin}"
  "${bin}"
  rm -f "${bin}"
}

echo "=== PUDN SECURITY LAB: STRICT UBSan (P0 / P1 / P2) ==="
run_suite "p0_rfc"      "${ACCEL_DIR}/bench/verify_native.c"         "undefined"
run_suite "p0_memory"   "${LAB_DIR}/p0_memory_bounds.c"              "undefined"
echo "--- [undefined] p0_fuzz_corpus ---"
clang -std=c11 -O1 -g -DPUDN_FUZZ_STANDALONE -fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -pthread \
  -I"${ACCEL_DIR}/include" -I"${PLAYER_DIR}/include" \
  "${SOURCES[@]}" "${LAB_DIR}/fuzz_parsers.c" -lm -o /tmp/pudn_lab_p0_fuzz
/tmp/pudn_lab_p0_fuzz "${LAB_DIR}/corpus"
rm -f /tmp/pudn_lab_p0_fuzz
run_suite "p0_crypto"   "${LAB_DIR}/p0_crypto_integrity.c"           "undefined"
run_suite "p0_security" "${PLAYER_DIR}/bench/verify_security.c"      "undefined"
run_suite "p1_dist"     "${LAB_DIR}/p1_distributed_adversarial.c"    "undefined"
run_suite "p1_net"      "${LAB_DIR}/p1_network_faults.c"             "undefined"
run_suite "p1_space"    "${PLAYER_DIR}/bench/stress_space_adversarial.c" "undefined"
run_suite "p2_scale"    "${LAB_DIR}/p2_scale_sybil_eclipse.c"        "undefined"
run_suite "p2_props"    "${LAB_DIR}/p2_state_machine_props.c"        "undefined"

echo "=== PUDN SECURITY LAB: P2 CROSS-IMPLEMENTATION CONFORMANCE (Python 3 vs C11) ==="
python3 "${LAB_DIR}/p2_conformance_py.py"

echo "=== PUDN SECURITY LAB: P3 CHAOS, FAILOVER & RESOURCE BUDGETS ==="
bash "${LAB_DIR}/p3_chaos_resilience.sh"

echo "=== PUDN SECURITY LAB: P4 REAL-WORLD CHAOS, IMPAIRMENT & SOAK ==="
run_suite "p4_realworld" "${LAB_DIR}/p4_realworld_stress.c" "undefined"

echo "=== PUDN SECURITY LAB: P5 DEEP ADVERSARIAL, HTTP & SIDE-CHANNEL ==="
run_suite "p5_deep"      "${LAB_DIR}/p5_deep_adversarial.c" "undefined"

echo "=== PUDN SECURITY LAB: P6 LIVE P2P DEMAND-STREAMING & SEEK STRESS ==="
run_suite "p6_stream"    "${LAB_DIR}/p6_live_p2p_stream.c"  "undefined"
bash "${LAB_DIR}/p6_live_stream_e2e.sh"

echo "=== PUDN SECURITY LAB: P7 MULTI-FORMAT & DYNAMIC BLOCK-SIZE ==="
bash "${LAB_DIR}/p7_formats_and_blocks.sh"

echo "=== PUDN SECURITY LAB: P8 DESCRIPTOR, LINK & HTTP CONFORMANCE ==="
run_suite "p8_format"   "${LAB_DIR}/p8_format_link_http.c" "undefined"
bash "${LAB_DIR}/p8_node_regressions.sh"
run_suite "p9_handshake" "${LAB_DIR}/p9_link_bound_handshake.c" "undefined"

# Probe host TSan runtime support (runs automatically on Linux CI & compatible macOS toolchains)
if printf 'int main(void){return 0;}\n' | clang -x c -fsanitize=thread - -o /tmp/pudn_tsan_probe 2>/dev/null && /tmp/pudn_tsan_probe 2>/dev/null; then
  rm -f /tmp/pudn_tsan_probe
  echo "=== PUDN SECURITY LAB: ThreadSanitizer (TSan) ==="
  run_suite "p1_dist" "${LAB_DIR}/p1_distributed_adversarial.c" "thread"
  run_suite "p1_net"    "${LAB_DIR}/p1_network_faults.c"          "thread"
  run_suite "p6_stream" "${LAB_DIR}/p6_live_p2p_stream.c"         "thread"
  run_suite "p9_handshake" "${LAB_DIR}/p9_link_bound_handshake.c" "thread"
else
  rm -f /tmp/pudn_tsan_probe
  echo "=== [SKIP] Host TSan runtime unavailable on this OS toolchain (UBSan + 8-thread concurrency passed) ==="
fi

echo "ALL PUDN SECURITY LAB P0/P1/P2/P3/P4/P5/P6/P7/P8/P9 SUITES PASSED!"
