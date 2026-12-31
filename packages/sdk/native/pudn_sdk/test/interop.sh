#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# The session tool and the standalone node must exchange objects both ways.
# Build both first.
set -euo pipefail

SDK_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PUDN="${SDK_DIR}/pudn"
NODE_BIN="${SDK_DIR}/../../../player/native/pudn_player/pudn_node"
WORK="$(mktemp -d)"
SEED_PID=""
RELAY_PID=""
BOX_PID=""
export PUDN_HOME="${WORK}/home" PUDN_DOWNLOADS="${WORK}/downloads" PUDN_LOCAL_ONLY=1 PUDN_NO_DISCOVERY=1

cleanup() {
  "${PUDN}" stop >/dev/null 2>&1 || true
  PUDN_HOME="${WORK}/second" "${PUDN}" stop >/dev/null 2>&1 || true
  PUDN_HOME="${WORK}/third" "${PUDN}" stop >/dev/null 2>&1 || true
  for pid in "${SEED_PID}" "${RELAY_PID}" "${BOX_PID}"; do
    if [[ -n "${pid}" ]]; then kill "${pid}" 2>/dev/null || true; fi
  done
  wait 2>/dev/null || true
  rm -rf "${WORK}"
}
trap cleanup EXIT

# Says which command failed, and what the last transfer printed
tell_failure() {
  echo "  [FAIL] line $1: $2" >&2
  if [[ -f "${WORK}/give.log" ]]; then sed 's/^/    /' "${WORK}/give.log" >&2; fi
}
trap 'tell_failure "${LINENO}" "${BASH_COMMAND}"' ERR

make_album() {
  mkdir -p "$1/disc two"
  head -c 70000 /dev/urandom > "$1/01 first.bin"
  head -c 90001 /dev/urandom > "$1/disc two/02.bin"
  : > "$1/empty.txt"
}
make_album "${WORK}/From Node"
make_album "${WORK}/From Session"

"${NODE_BIN}" seed --data-dir "${WORK}/seed" --peer-port 7831 --input "${WORK}/From Node" \
  --out-pudn "${WORK}/node.pudn" > "${WORK}/seed.log" 2>&1 &
SEED_PID=$!
for _ in $(seq 100); do
  if grep -q "SHARE LINK" "${WORK}/seed.log"; then break; fi
  sleep 0.05
done
LINK="$(sed -n 's/.*SHARE LINK: //p' "${WORK}/seed.log")"
"${PUDN}" get "${LINK}" --to "${WORK}/downloads" --detach > "${WORK}/get.log" 2>&1
for _ in $(seq 100); do
  if diff -r "${WORK}/From Node" "${WORK}/downloads/From Node" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
diff -r "${WORK}/From Node" "${WORK}/downloads/From Node"
echo "  [OK] a session downloads from a standalone node"

ID="$("${PUDN}" list | awk 'NR == 1 { print $1 }')"
"${PUDN}" limit "${ID}" --down 500000 --up 400000
"${PUDN}" label "${ID}" --name "Music"
"${PUDN}" goal "${ID}" --ratio 150 --seconds 3600
"${PUDN}" priority "${ID}" --to high --files 0
"${PUDN}" turn "${ID}" --to first
"${PUDN}" queue --most 5 --patience 30
"${PUDN}" move "${ID}" --to "${WORK}/moved"
for _ in $(seq 100); do
  if diff -r "${WORK}/From Node" "${WORK}/moved/From Node" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
diff -r "${WORK}/From Node" "${WORK}/moved/From Node"
"${PUDN}" check "${ID}"
for want in '"label":"Music"' '"downloadLimit":500000' '"uploadLimit":400000' '"goalRatio":150' '"goalSeconds":3600'; do
  "${PUDN}" info "${ID}" | grep -q "${want}"
done
"${PUDN}" files "${ID}" | grep -q '"priority":"high"'
"${PUDN}" details "${ID}" | grep -q '"map":"'
"${PUDN}" goal "${ID}" --usual
"${PUDN}" info "${ID}" | grep -q '"ownGoal":false'
if "${PUDN}" turn "${ID}" --to middle 2>/dev/null; then false; fi
if "${PUDN}" limit "${ID}" --down fast 2>/dev/null; then false; fi
echo "  [OK] what is decided about an object holds"

LINK="$("${PUDN}" share "${WORK}/From Session" 2>/dev/null | grep -o 'pudn://[^ ]*' | head -1)"
"${NODE_BIN}" sync --data-dir "${WORK}/sync" --peer-port 7832 --uri "${LINK}" --out "${WORK}/copy" > "${WORK}/sync.log" 2>&1
diff -r "${WORK}/From Session" "${WORK}/copy"
echo "  [OK] a standalone node downloads from a session"

# A box asks about everybody who comes, stays for the next one, and closes with its command
second() { PUDN_HOME="${WORK}/second" PUDN_DOWNLOADS="${WORK}/second-downloads" "${PUDN}" "$@"; }
wait_for() {
  for _ in $(seq 200); do
    if grep -qs "$1" "$2"; then return 0; fi
    sleep 0.1
  done
  cat "$2" >&2
  return 1
}
"${PUDN}" relay --port 7833 --no-discovery > "${WORK}/relay.log" 2>&1 &
RELAY_PID=$!
wait_for "relay on port" "${WORK}/relay.log"
"${PUDN}" stop >/dev/null 2>&1
export PUDN_RELAY=127.0.0.1:7833
echo "wanted" > "${WORK}/wanted.txt"
echo "unwanted" > "${WORK}/unwanted.txt"
mkfifo "${WORK}/answers"
exec 3<>"${WORK}/answers"
"${PUDN}" receive --box < "${WORK}/answers" > "${WORK}/box.out" 2> "${WORK}/box.err" &
BOX_PID=$!
wait_for "pudn://drop" "${WORK}/box.out"
CODE="$(head -1 "${WORK}/box.out")"
echo y >&3
second send "${WORK}/wanted.txt" --to "${CODE}" --note "Take this" > "${WORK}/give.log" 2>&1
wait_for "wanted.txt" "${WORK}/box.out"
cmp "${WORK}/wanted.txt" "${WORK}/downloads/wanted.txt"
grep -q "sent: Take this" "${WORK}/box.err"
echo n >&3
if second send "${WORK}/unwanted.txt" --to "${CODE}" > "${WORK}/give.log" 2>&1; then exit 1; fi
grep -q "They said no" "${WORK}/give.log"
[[ ! -e "${WORK}/downloads/unwanted.txt" ]]
kill -TERM "${BOX_PID}"
wait "${BOX_PID}"
if "${PUDN}" drops | grep -q waiting; then exit 1; fi
echo "  [OK] a box asks about each sender and closes with its command"

if "${PUDN}" receive --box --detach > "${WORK}/left.log" 2>&1; then exit 1; fi
CODE="$("${PUDN}" receive --box --detach --yes | head -1)"
"${PUDN}" drops | grep -q "waiting *${CODE}"
PLAIN="$(echo "${CODE}" | tr -d - | tr '[:upper:]' '[:lower:]')"
"${PUDN}" drops "${PLAIN}" | head -1 | grep -qx "${CODE}"
if "${PUDN}" drops "${PLAIN%??}" > /dev/null 2>&1; then exit 1; fi
"${PUDN}" drops "${PLAIN}" --close
if "${PUDN}" drops | grep -q waiting; then exit 1; fi
echo "  [OK] a box left alone needs --yes, and can be found and closed"

# Two devices see each other in a circle, and one sends to the other by picking it
"${PUDN}" circle < "${WORK}/answers" > "${WORK}/circle.out" 2> "${WORK}/circle.err" &
BOX_PID=$!
wait_for "circle=1" "${WORK}/circle.out"
LINK="$(grep -o 'pudn://[^ ]*' "${WORK}/circle.out" | head -1)"
second circle "${LINK}" --yes --detach > "${WORK}/joined.out"
wait_for "is here" "${WORK}/circle.err"
for _ in $(seq 100); do
  DEVICE="$(second drops --json | sed -n 's/.*"devices":\[{[^]]*"id":"\([0-9a-f]*\)"}\].*/\1/p')"
  if [[ -n "${DEVICE}" ]]; then break; fi
  sleep 0.1
done
echo "picked" > "${WORK}/picked.txt"
echo y >&3
second send "${WORK}/picked.txt" --to "${DEVICE}" > "${WORK}/give.log" 2>&1
wait_for "picked.txt" "${WORK}/circle.out"
cmp "${WORK}/picked.txt" "${WORK}/downloads/picked.txt"
second stop > /dev/null
wait_for "left" "${WORK}/circle.err"
kill -HUP "${BOX_PID}"
wait "${BOX_PID}"
if "${PUDN}" drops | grep -q waiting; then exit 1; fi
echo "  [OK] devices of a circle see each other come and go, and send by picking one"

# A device that calls itself like a contact must not get what was meant for the contact
second name Ana > /dev/null
CODE="$("${PUDN}" receive --box --detach --yes --remember | head -1)"
second send "${WORK}/wanted.txt" --to "${CODE}" --remember > "${WORK}/give.log" 2>&1
"${PUDN}" contacts | grep -q Ana
LINK="$("${PUDN}" circle --yes --detach | grep -o 'pudn://[^ ]*' | head -1)"
second circle "${LINK}" --yes --detach > /dev/null
for _ in $(seq 100); do
  if "${PUDN}" drops --json | grep -q '"device":"[a-z]*","name":"Ana"\|"name":"Ana","device"'; then break; fi
  sleep 0.1
done
if "${PUDN}" send "${WORK}/picked.txt" --to Ana --detach > "${WORK}/give.log" 2>&1; then exit 1; fi
grep -q "Several have this name" "${WORK}/give.log"
CONTACT="$("${PUDN}" contacts | sed -n 's/^\([0-9a-f]*\) .*Ana.*/\1/p')"
"${PUDN}" send "${WORK}/picked.txt" --to "${CONTACT}" --detach > "${WORK}/give.log" 2>&1
grep -q "as soon as they are there" "${WORK}/give.log"
echo "  [OK] a device cannot take what is meant for a contact of the same name"

# Two devices of one name are told apart by the same marks everywhere
third() { PUDN_HOME="${WORK}/third" "${PUDN}" "$@"; }
third name Ana > /dev/null
third circle "${LINK}" --yes --detach > /dev/null
marks_of() { "$@" drops --json | grep -o '"mark":"[0-9A-F]*"' | sort | tr -d '\n'; }
MARKS=""
for _ in $(seq 100); do
  MARKS="$(marks_of "${PUDN}" || true)"
  if [[ "$(grep -o mark <<< "${MARKS}" | wc -l)" -eq 2 ]]; then break; fi
  sleep 0.1
done
OWN="$(third drops --json | sed -n 's/.*"selfMark":"\([0-9A-F]*\)".*/\1/p')"
grep -q "\"${OWN}\"" <<< "${MARKS}"
if "${PUDN}" send "${WORK}/picked.txt" --to Ana --detach > "${WORK}/give.log" 2>&1; then exit 1; fi
grep -q "Ana ${OWN} (" "${WORK}/give.log"
"${PUDN}" send "${WORK}/picked.txt" --to "Ana ${OWN}" > "${WORK}/give.log" 2>&1
echo "  [OK] two devices of one name are told apart by their marks"

# Whether a file that is not text holds these bytes
holds() { LC_ALL=C grep -q -- "$2" "$1"; }

# A photo goes without the place it was taken at, and one that cannot be checked waits for a yes
printf '\377\330\377<a exif:GPSLatitude="18,27.5N" model="Camera">the picture\377\331' > "${WORK}/beach.jpg"
cp "${WORK}/beach.jpg" "${WORK}/original.jpg"
printf 'GIF89a...' > "${WORK}/moving.gif"
CODE="$("${PUDN}" receive --box --detach --yes | head -1)"
second send "${WORK}/beach.jpg" --to "${CODE}" > "${WORK}/give.log" 2>&1
grep -q "place 1 file was taken at is left out" "${WORK}/give.log"
holds "${WORK}/beach.jpg" "18,27"
holds "${WORK}/downloads/beach.jpg" 'model="Camera"'
if holds "${WORK}/downloads/beach.jpg" "18,27"; then exit 1; fi
cmp "${WORK}/beach.jpg" "${WORK}/original.jpg"
if second send "${WORK}/moving.gif" --to "${CODE}" --yes < /dev/null > "${WORK}/give.log" 2>&1; then exit 1; fi
grep -q "moving.gif may tell" "${WORK}/give.log"
grep -q "Nothing was sent" "${WORK}/give.log"
[[ ! -e "${WORK}/downloads/moving.gif" ]]
echo y | second send "${WORK}/moving.gif" --to "${CODE}" > "${WORK}/give.log" 2>&1
cmp "${WORK}/moving.gif" "${WORK}/downloads/moving.gif"
second send "${WORK}/beach.jpg" --to "${CODE}" --keep-place > "${WORK}/give.log" 2>&1
cmp "${WORK}/beach.jpg" "${WORK}/downloads/beach (2).jpg"
"${PUDN}" drops "${CODE}" --close
echo "  [OK] photos are sent without their place, and nothing unchecked without a yes"
