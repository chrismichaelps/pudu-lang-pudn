#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Tests of the laboratory itself.
# Usage: run.sh [plain|address|undefined|thread]
# TIER 1 to 4 also runs the scenarios of these tiers and shows what each of the
# acceptance criteria rests on. Tiers from 2 on need the programs of PUDN built.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LAB="$(dirname "${HERE}")"
KIND="${1:-plain}"
TIER="${TIER:-0}"
WORK="$(mktemp -d)"
CC_BIN="${CC:-clang}"
LAYERS=(base crypto model report sim platform wire real security run)
FLAGS=(-std=c11 -O1 -g -Wall -Wextra -Werror -Wshadow -pthread)

finish() {
  if [[ -x "${LAB}/dist/pssl" ]]; then "${LAB}/dist/pssl" cleanup --workspace "${WORK}/workspace" >/dev/null 2>&1 || true; fi
  rm -rf "${WORK}"
}
trap finish EXIT

if [[ "$(uname -s)" == "Darwin" ]]; then FLAGS+=(-D_DARWIN_C_SOURCE); else FLAGS+=(-D_GNU_SOURCE); fi

case "${KIND}" in
  plain) ;;
  address | undefined | thread)
    # The instruments of some installed compilers hang on macOS; those of the system do not
    if [[ -z "${CC:-}" && "$(uname -s)" == "Darwin" ]]; then CC_BIN="/usr/bin/clang"; fi

    FLAGS+=("-fsanitize=${KIND}" -fno-sanitize-recover=all -fno-omit-frame-pointer)
    ;;
  *) echo "Usage: run.sh [plain|address|undefined|thread]" >&2; exit 2 ;;
esac

for layer in "${LAYERS[@]}"; do FLAGS+=("-I${LAB}/src/${layer}"); done

python3 -B "${HERE}/spacing.py" --check "${LAB}"/src/*/*.[ch] "${LAB}"/fuzz/*.[ch] "${HERE}"/*.c

mkdir "${WORK}/self"

for layer in "${LAYERS[@]}"; do
  mkdir -p "${WORK}/objects/${layer}"
  printf '%s\0' "${LAB}/src/${layer}"/*.c |
    (cd "${WORK}/objects/${layer}" && xargs -0 -n 2 -P 4 "${CC_BIN}" "${FLAGS[@]}" -c)
done

for program in self_test calibration_test; do
  "${CC_BIN}" "${FLAGS[@]}" "${HERE}/${program}.c" "${WORK}/objects"/*/*.o -lm -o "${WORK}/${program}"
done

"${WORK}/self_test" "${WORK}/self" "${LAB}/adapters"

# Times on real sockets are held against the clock, so they are measured without an instrument
if [[ "${KIND}" == "plain" ]]; then
  "${WORK}/calibration_test"
else
  for part in delay rate loss bursts order times partitions shares; do "${WORK}/calibration_test" "${part}"; done
fi

if [[ "${TIER}" -ge 1 ]]; then bash "${HERE}/criteria.sh" "${TIER}" "${WORK}/workspace"; fi
