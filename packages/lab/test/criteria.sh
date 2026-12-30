#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Shows for each of the twenty acceptance criteria what it rests on, by doing it.
# A criterion whose tier was not asked for is said to be not executed, never passed.
# Usage: criteria.sh TIER WORKSPACE
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LAB="$(dirname "${HERE}")"
TIER="${1:?tier}"
WORK="${2:?workspace}"
PSSL="${LAB}/dist/pssl"
FAILED=0
export PSSL_WORKSPACE="${WORK}"

# Every command of the laboratory must end like this, or the criterion does not hold
expect_exit() {
  local wanted="$1"
  local got=0
  shift
  "$@" > "${WORK}.out" 2>&1 || got=$?

  if [[ "${got}" -ne "${wanted}" ]]; then
    echo "ended with ${got} instead of ${wanted}: $*" >&2
    tail -40 "${WORK}.out" >&2
    return 1
  fi
}

passes() { expect_exit 0 "$@"; }

criterion() {
  local number="$1" least="$2" about="$3" work="$4"

  if [[ "${TIER}" -lt "${least}" ]]; then
    printf '  [--] %2d %s: not executed, belongs to tier %d\n' "${number}" "${about}" "${least}"
    return
  fi

  if "${work}"; then
    printf '  [OK] %2d %s\n' "${number}" "${about}"
  else
    printf '  [FAIL] %2d %s\n' "${number}" "${about}"
    FAILED=1
  fi
}

run_quiet() { passes "${PSSL}" run "$@" --quiet; }

last_run() { ls -d "${WORK}/runs/"*"-$1" | tail -1; }

no_machine() { bash "${LAB}/build.sh" > /dev/null; passes "${PSSL}" init; }
core_in_c() { [[ -z "$(find "${LAB}/src" -type f ! -name '*.c' ! -name '*.h')" ]]; }
logical() { run_quiet one-to-many && run_quiet every-role; }
processes() { run_quiet real-one-to-two && grep -q '"sim_process_count"' "$(last_run real-one-to-two)/report.json"; }
hybrid() { run_quiet real-model-serves && grep -q '"fidelity": "mixed"' "$(last_run real-model-serves)/report.json"; }

deterministic() {
  run_quiet churn --bundle || return 1
  passes "${PSSL}" replay "$(last_run churn)/bundle" && grep -q 'same events' "${WORK}.out"
}

impairment() { run_quiet --category network --tier 1; }
roles() { run_quiet every-role && run_quiet relay-only; }
relays() { run_quiet relay-only && run_quiet relay-failover && run_quiet relay-limits; }
adversaries() { run_quiet --category security --tier 1; }
storage() { run_quiet --category storage --tier 1; }

limits() {
  # A program that may use less memory than it needs has to be stopped, and the report has to say so
  expect_exit 1 "${PSSL}" run real-one-to-two --set limits.memory=2097152 --quiet || return 1
  grep -q 'ended for using more than allowed' "${WORK}.out" || return 1
  "${PSSL}" network walls > /dev/null
}

memory_safety() { TIER=0 bash "${HERE}/run.sh" address > "${WORK}.out" 2>&1 && TIER=0 bash "${HERE}/run.sh" undefined > "${WORK}.out" 2>&1; }

fuzzing() {
  # First it has to find what was planted, then it may say that it found nothing elsewhere
  bash "${LAB}/fuzz/build.sh" > "${WORK}.out" 2>&1 || return 1
  expect_exit 1 "${PSSL}" fuzz planted deep --runs 400000 --seed 7 --quiet || return 1
  expect_exit 1 "${PSSL}" fuzz planted overrun --runs 2000 --seed 7 --quiet || return 1
  passes "${PSSL}" fuzz planted sound --runs 2000 --quiet || return 1
  passes "${PSSL}" fuzz own --time 3 --runs 1000000 --quiet || return 1
  passes "${PSSL}" fuzz engine --time 3 --runs 1000000 --quiet
}

stress() { run_quiet thousand-peers && passes "${PSSL}" stress one-to-many --vary peers --values 10,100,1000 --quiet; }

reports() {
  local format

  for format in json csv text markdown; do passes "${PSSL}" run one-to-one --format "${format}" || return 1; done

  "${PSSL}" run one-to-one --format json | python3 -c 'import json, sys; assert json.load(sys.stdin)["verdict"] == "passed"'
}

reproduction() {
  # A defect fails, its bundle holds no secret, and running the bundle fails in the same way
  expect_exit 1 "${PSSL}" run hostile-corrupt --set 'participants.2.defects=["no-verify"]' --quiet || return 1
  local bundle
  bundle="$(last_run hostile-corrupt)/bundle"
  passes "${PSSL}" replay "${bundle}" || return 1
  grep -q 'it was failed, and now it is failed' "${WORK}.out" && ! grep -rqF "${HOME}" "${bundle}" && ! grep -rqE 'pudn://v1/[0-9a-f]{8}' "${bundle}"
}

interoperability() { passes "${PSSL}" conformance model pudn pudn-node reference-peer --only transfer && passes "${PSSL}" conformance --only serialization; }
itself() { TIER=0 bash "${HERE}/run.sh" plain > "${WORK}.out" 2>&1; }

evidence() {
  run_quiet one-to-one && grep -q 'No socket was opened' "$(last_run one-to-one)/report.txt" || return 1
  [[ "${TIER}" -lt 2 ]] || passes "${PSSL}" network check
}

criterion 1 1 "builds and runs without a virtual machine" no_machine
criterion 2 1 "core written in C" core_in_c
criterion 3 1 "logical simulation" logical
criterion 4 2 "independent real processes" processes
criterion 5 2 "models and real programs in one experiment" hybrid
criterion 6 1 "deterministic scheduling" deterministic
criterion 7 1 "network impairment" impairment
criterion 8 1 "several roles" roles
criterion 9 1 "relays" relays
criterion 10 1 "hostile participants" adversaries
criterion 11 1 "faults of the storage" storage
criterion 12 2 "limits on resources" limits
criterion 13 3 "instruments for memory safety" memory_safety
criterion 14 3 "fuzzing" fuzzing
criterion 15 1 "stress" stress
criterion 16 1 "reports for machines" reports
criterion 17 1 "a failure can be reproduced" reproduction
criterion 18 2 "interoperability of implementations" interoperability
criterion 19 1 "tests of the laboratory itself" itself
criterion 20 1 "simulated and real evidence told apart" evidence

if [[ "${TIER}" -ge 2 ]]; then passes "${PSSL}" run --tier 2 --quiet || FAILED=1; fi

if [[ "${TIER}" -ge 3 ]]; then
  passes "${PSSL}" run --tier 3 --quiet || FAILED=1

  for implementation in pudn pudn-node; do passes "${PSSL}" security "${implementation}" --quiet || FAILED=1; done
fi

if [[ "${TIER}" -ge 4 ]]; then
  passes "${PSSL}" run --tier 4 --quiet || FAILED=1
  passes "${PSSL}" conformance --quiet || FAILED=1
fi

rm -f "${WORK}.out"
exit "${FAILED}"
