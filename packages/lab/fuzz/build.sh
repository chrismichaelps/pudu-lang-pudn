#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds the fuzz programs: engine, own, and planted.
# Usage: build.sh [engine|own|planted]...
# SANITIZE chooses the instruments, address and undefined behaviour unless said
# otherwise. OUT_DIR chooses where the programs go.
set -euo pipefail

FUZZ="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LAB="$(dirname "${FUZZ}")"
PLAYER="${LAB}/../player/native/pudn_player"
SDK="${LAB}/../sdk/native/pudn_sdk"
ACCEL="${LAB}/../core/native/pudn_accel"
OUT_DIR="${OUT_DIR:-${LAB}/dist}"
CC_BIN="${CC:-clang}"

# The instruments of some installed compilers hang on macOS; those of the system do not
if [[ -z "${CC:-}" && "$(uname -s)" == "Darwin" ]]; then CC_BIN="/usr/bin/clang"; fi

if [[ "$(uname -s)" == "Darwin" ]]; then FEATURE="-D_DARWIN_C_SOURCE"; else FEATURE="-D_GNU_SOURCE"; fi

FLAGS=(-std=c11 -O1 -g -pthread -fno-omit-frame-pointer "-fsanitize=${SANITIZE:-address,undefined}" -fno-sanitize-recover=all)
COVER=()

if "${CC_BIN}" --version | grep -q clang; then COVER=(-fsanitize-coverage=trace-pc-guard); fi

sources_of() {
  case "$1" in
    engine)
      local part
      for part in json_doc descriptor link net mp4_probe media_probe subtitle publisher lan_discovery secure_wire wan_relay stream_engine peer_wire http_core http_server; do echo "${PLAYER}/src/${part}.c"; done
      ls "${SDK}"/src/*.c | grep -v '/cli[a-z_]*\.c$'
      find "${ACCEL}/src" -name '*.c'
      ;;
    own) ls "${LAB}"/src/{base,crypto,model,platform,wire}/*.c ;;
    planted) ;;
    *) echo "There is no fuzz program $1" >&2; exit 2 ;;
  esac
}

includes_of() {
  case "$1" in
    engine) echo "-I${PLAYER}/include -I${ACCEL}/include -I${SDK}/include -I${SDK}/src" ;;
    own) for layer in base crypto model platform wire; do echo "-I${LAB}/src/${layer}"; done ;;
  esac
}

build() {
  local name="$1"
  local job
  local work="${OUT_DIR}/obj-fuzz-${name}"
  local includes
  read -r -a includes <<< "$(includes_of "${name}" | tr '\n' ' ')"
  rm -rf "${work}"
  mkdir -p "${work}"

  local jobs=()
  local file

  while IFS= read -r file; do
    # Lower layers of the engine choose their own feature macros
    local extra=()

    if [[ "${file}" != "${PLAYER}"/* && "${file}" != "${ACCEL}"/* ]]; then extra=("${FEATURE}"); fi

    "${CC_BIN}" "${FLAGS[@]}" ${COVER[@]+"${COVER[@]}"} ${extra[@]+"${extra[@]}"} ${includes[@]+"${includes[@]}"} -I"${FUZZ}" -c "${file}" -o "${work}/$(basename "${file}" .c).o" &
    jobs+=("$!")
  done < <(sources_of "${name}"; echo "${FUZZ}/${name}.c")

  for job in "${jobs[@]}"; do wait "${job}"; done

  # The harness itself is not counted
  "${CC_BIN}" "${FLAGS[@]}" "${FEATURE}" -I"${FUZZ}" -c "${FUZZ}/harness.c" -o "${work}/harness.o"
  "${CC_BIN}" "${FLAGS[@]}" "${work}"/*.o -lm -o "${OUT_DIR}/fuzz-${name}"
  rm -rf "${work}"
  echo "Built ${OUT_DIR}/fuzz-${name}"
}

if [[ $# -eq 0 ]]; then set -- engine own planted; fi

for name in "$@"; do build "${name}"; done
