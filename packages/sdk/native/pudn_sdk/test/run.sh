#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Runs the session tests under one checker.
# Usage: run.sh [undefined|address|thread|memory]
# TESTS names the tests to run, when not all.
# "memory" uses the macOS guarded allocator and leak checker, for hosts whose
# compiler runtime cannot start. Exits 77 when the host cannot run a checker.
set -euo pipefail

TEST_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK_DIR="$(dirname "${TEST_DIR}")"
KIND="${1:-undefined}"
CC_BIN="${CC:-clang}"
TOOLS_CC="/Library/Developer/CommandLineTools/usr/bin/clang"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT
FEATURE="-D_GNU_SOURCE"
if [[ "$(uname -s)" == "Darwin" ]]; then FEATURE="-D_DARWIN_C_SOURCE"; fi

skip() {
  echo "SKIPPED ${KIND}: $1"
  exit 77
}

# A broken runtime hangs or crashes before main, so give it five seconds
runtime_works() {
  local pid
  printf 'int main(void) { return 0; }\n' > "${WORK}/probe.c"
  "${CC_BIN}" "-fsanitize=${KIND}" "${WORK}/probe.c" -o "${WORK}/probe" 2>/dev/null || return 1
  ("${WORK}/probe" 2>/dev/null) 2>/dev/null &
  pid=$!
  for _ in $(seq 50); do
    if ! kill -0 "${pid}" 2>/dev/null; then
      wait "${pid}" 2>/dev/null
      return
    fi
    sleep 0.1
  done
  kill -9 "${pid}" 2>/dev/null
  wait "${pid}" 2>/dev/null || true
  return 1
}

CHECK=()
if [[ "${KIND}" == "memory" ]]; then
  [[ -f /usr/lib/libgmalloc.dylib ]] || skip "the guarded allocator is only on macOS"
else
  # Another installed compiler on macOS may have a runtime that starts
  if ! runtime_works; then
    [[ -z "${CC:-}" && -x "${TOOLS_CC}" ]] || skip "this compiler's runtime does not start on this system"
    CC_BIN="${TOOLS_CC}"
    SDKROOT="$(xcrun --show-sdk-path)"
    export CC="${CC_BIN}" SDKROOT
    runtime_works || skip "this compiler's runtime does not start on this system"
  fi
  CHECK=("-fsanitize=${KIND}")
  export SANITIZE="${KIND}"
fi

export UBSAN_OPTIONS="halt_on_error=1" ASAN_OPTIONS="detect_leaks=${DETECT_LEAKS:-0}" TSAN_OPTIONS="halt_on_error=1"
OUT_DIR="${WORK}/build" bash "${SDK_DIR}/build.sh" >/dev/null
for name in ${TESTS:-session_test manage_test drop_test channel_test location_test}; do
  "${CC_BIN}" -std=c11 -O1 -g -Wall -Wextra -Werror -pthread ${CHECK[@]+"${CHECK[@]}"} "${FEATURE}" \
    -I"${SDK_DIR}/include" -I"${SDK_DIR}/src" -I"${SDK_DIR}/../../../player/native/pudn_player/include" \
    "${TEST_DIR}/${name}.c" "${WORK}/build/libpudn_sdk.a" -lm -o "${WORK}/${name}"
  mkdir "${WORK}/${name}-data" "${WORK}/${name}-leaks"
  if [[ "${KIND}" == "memory" ]]; then
    echo "${name}: guarded allocator"
    DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib "${WORK}/${name}" "${WORK}/${name}-data" 2> >(grep -v '^GuardMalloc' >&2)
    echo "${name}: leak check"
    MallocStackLogging=1 leaks --atExit -- "${WORK}/${name}" "${WORK}/${name}-leaks" > "${WORK}/leaks.txt" 2>&1 || {
      sed '/^Binary Images/,$d' "${WORK}/leaks.txt" | tail -80
      exit 1
    }
    grep 'leaks for' "${WORK}/leaks.txt"
  else
    "${WORK}/${name}" "${WORK}/${name}-data"
  fi
done
