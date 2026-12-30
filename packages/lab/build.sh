#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds the pssl command. It needs a C11 compiler and nothing else.
# Usage: build.sh [release|debug|analyze]
# SANITIZE=address|undefined|thread instruments it, OUT_DIR chooses where it goes.
# Each folder of src is a layer that may include only itself and the ones before it.
set -euo pipefail

LAB="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
KIND="${1:-release}"
OUT_DIR="${OUT_DIR:-${LAB}/dist}"
CC_BIN="${CC:-clang}"
LAYERS=(base crypto model report sim platform wire real security run cli)
FLAGS=(-std=c11 -Wall -Wextra -Werror -Wshadow -pthread)
LIBRARIES=(-lm)

if [[ "$(uname -s)" == "Darwin" ]]; then FLAGS+=(-D_DARWIN_C_SOURCE); else FLAGS+=(-D_GNU_SOURCE); fi

case "${KIND}" in
  release) FLAGS+=(-O2) ;;
  debug) FLAGS+=(-O0 -g) ;;
  analyze) ;;
  *) echo "Usage: build.sh [release|debug|analyze]" >&2; exit 2 ;;
esac

if [[ -n "${SANITIZE:-}" ]]; then FLAGS+=("-fsanitize=${SANITIZE}" -fno-sanitize-recover=all -fno-omit-frame-pointer -g); fi

# A layer that reaches up is the first step to a cycle
SEEN=""

for layer in "${LAYERS[@]}"; do
  SEEN="${SEEN} ${layer}"
  FLAGS+=("-I${LAB}/src/${layer}")

  for header in $(grep -hoE '^#include "[a-z_]+\.h"' "${LAB}/src/${layer}"/*.[ch] | cut -d'"' -f2 | sort -u); do
    owner="$(basename "$(dirname "$(ls "${LAB}"/src/*/"${header}")")")"

    if [[ " ${SEEN} " != *" ${owner} "* ]]; then
      echo "Layer ${layer} may not use ${owner}/${header}" >&2
      exit 1
    fi
  done
done

if [[ "${KIND}" == "analyze" ]]; then
  for layer in "${LAYERS[@]}"; do
    for file in "${LAB}/src/${layer}"/*.c; do "${CC_BIN}" "${FLAGS[@]}" --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text "${file}" & done

    for job in $(jobs -p); do wait "${job}"; done
  done

  echo "No finding"
  exit 0
fi

OBJ="${OUT_DIR}/obj"
rm -rf "${OBJ}"
mkdir -p "${OBJ}"

for layer in "${LAYERS[@]}"; do
  for file in "${LAB}/src/${layer}"/*.c; do
    "${CC_BIN}" "${FLAGS[@]}" -c "${file}" -o "${OBJ}/${layer}_$(basename "${file}" .c).o" &
  done
done

for job in $(jobs -p); do wait "${job}"; done

"${CC_BIN}" "${FLAGS[@]}" "${OBJ}"/*.o "${LIBRARIES[@]}" -o "${OUT_DIR}/pssl"
rm -f "${OUT_DIR}/libpssl.a"
ar rcs "${OUT_DIR}/libpssl.a" $(ls "${OBJ}"/*.o | grep -v '/cli_main\.o$')
rm -rf "${OBJ}"
echo "Built ${OUT_DIR}/pssl"
