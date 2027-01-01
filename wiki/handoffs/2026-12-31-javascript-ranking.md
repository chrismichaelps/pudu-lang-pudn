---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — JavaScript ranking (2026-12-31)

## Done

- The decided design of JavaScript source ranking is recorded on [[src/PudnSdk]].
- The native engine already ranks download sources. The rules of that ranking are in `packages/sdk/native/pudn_sdk/src/rank.c` and `rank.h`.
- The JavaScript code does this now. The rules are in `packages/sdk/js/src/peer/exchange/rank.js`.
- The swarm in `packages/sdk/js/src/peer/exchange/swarm.js` seats, judges, and lets go of sources.
- The schedule in `packages/sdk/js/src/peer/exchange/schedule.js` says when a source alone holds a missing block.
- A JavaScript download keeps at most eight connections (`MAX_SOURCES` in `packages/sdk/js/src/peer/exchange/swarm.js`).
- Tests in `packages/sdk/js/test/peer/rank.test.js` passed: twenty slow sources come before two fast ones and only eight have a place; a slower source that left still lets untried ones take a turn; addresses where nobody answers never hold more than a few places; a source that alone holds a missing block is known to the schedule.
- The full JavaScript package test suite passed: 86 tests, 0 failed.
- Measured on one computer over the loopback interface, one run per case, with a 16 MB file, block size 65536, the origin paused after the seeders held the file, slow sources limited to 100 kB/s and fast ones to 4 MB/s, and the slow ones known first. A JavaScript download kept at most eight connections. With 20 slow sources the download took 23.27 s, and the slow sources uploaded 16842752 bytes. With 20 slow and 4 fast sources the download took 10.417 s; the slow sources uploaded 5505024 bytes and the fast sources uploaded 11534336 bytes.

## Decided

- This is the same ranking idea as the native engine. The JavaScript download still keeps eight connections.
- With eight known sources or fewer, none is asked to leave.
- With more, each seated source is measured for at least two seconds, or up to ten seconds when its blocks are large or rare (fewer than two blocks).
- The slowest make room for sources that were not tried yet, or for those that were more than twice as fast.
- A source that alone holds a missing block stays, and is not asked to leave again within ten seconds.
- One that made room is not counted as failed.
- A speed is forgotten after one minute.
- At most four places at a time are being given up or are held by sources that gave nothing yet.
- Sources are compared at most once a second.
- Of equals, the first known source is seated first.
- A source that failed and has no remembered speed gets a place only when one is free.
- The rules live in `packages/sdk/js/src/peer/exchange/rank.js`. The swarm seats, judges, and lets go of sources. The schedule says when a source alone holds a missing block.
- Measured on one computer over the loopback interface, one run per case, with a 16 MB file, block size 65536, the origin paused after the seeders held the file, slow sources limited to 100 kB/s and fast ones to 4 MB/s, and the slow ones known first. A JavaScript download kept at most eight connections. With 20 slow sources the download took 23.27 s, and the slow sources uploaded 16842752 bytes. With 20 slow and 4 fast sources the download took 10.417 s; the slow sources uploaded 5505024 bytes and the fast sources uploaded 11534336 bytes.

## Open

- `real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnSdk]] · [[handoffs/2026-12-31-hour-of-real-programs]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnSdk]]
