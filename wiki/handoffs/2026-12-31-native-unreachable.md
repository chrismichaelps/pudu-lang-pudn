---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Native unreachable (2026-12-31)

## Done

- The decided design of the native keeper's unreachable count is recorded on [[subsystems/Circles]].
- The code does this now. The native keeper tells each member the devices that can be reached, and the number of the others as unreachable. A member that the keeper cannot reach is told no devices, and the number of members as unreachable.
- The native keeper already sends the unreachable count. That code is in `say_circle` in `packages/sdk/native/pudn_sdk/src/talk.c`.
- `circle_replace` can store a non-zero unreachable count. The check in `drop_test.c` that stores 2 is that store, not a live circle.
- A live native circle on this computer did not show a non-zero unreachable count.
- The drop test opens sessions with discovery off and local only, and with no relay of their own. Discovery therefore does not make every device reachable.
- A live session on this computer still announces its loopback address. `sdk_object_ways` adds that address when the session is local only, or when the host is its own.
- A loopback keeper may dial that loopback address, so every real member of such a circle is reachable.
- A session with a relay of its own treats every device as reachable.
- Loopback sessions and own-relay sessions therefore cannot show a non-zero unreachable count. A member whose address has no allowed hint would be needed, and a real local session does not announce such an address.
- The JavaScript tests already show a non-zero unreachable count. Those tests are not a native measurement.
- The next action is done as a record. Loopback and own-relay sessions cannot show a non-zero count. This is not a live non-zero measurement.

## Decided

- The native keeper tells each member the devices that can be reached, and the number of the others as unreachable.
- A member that the keeper cannot reach is told no devices, and the number of members as unreachable.
- The keeper's own circle counts the members that nothing leads to.
- A device can be reached when it has an allowed address, or the session has a relay of its own, or discovery on the local network is on.
- Loopback sessions and own-relay sessions cannot show a non-zero unreachable count.
- `real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network.

## Open

- GitHub Laboratory on dev stays red until a push. Nothing was committed.
- Other laboratory gaps remain, including a network namespace on Linux, a home router, and a physical network.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[subsystems/Circles]] · [[src/PudnSdk]] · [[src/PudnSdk/Sending]] · [[handoffs/2026-12-31-hour-of-real-programs]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[subsystems/Circles]]
- [[src/PudnSdk]]
