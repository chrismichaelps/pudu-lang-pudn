---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Shared proxy bandwidth (2026-12-31)

## Done

- A laboratory proxy shares one bandwidth clock in each direction among all of its connections. Loss, bursts, and the order of bytes stay with each connection.
- The calibration condition `sockets: two connections share 2 MB/s` measured two connections that each carry 2 MB finishing together in 2.0556 s, against 2.0533 s defined, slack 0.25 s.
- The plain laboratory run passed 1201 self-test checks and 62 calibration conditions, none failing. Instrument builds were not run again.
- The real relay scenarios `real-relays` and `real-relay-failover` have now been run. `real-relays` passed in 1.88 s, in process mode, with real process evidence. `real-relay-failover` passed in 4.89 s. The runs were on one computer. The record is in [[handoffs/2026-12-31-real-relays]].

## Decided

- A laboratory proxy shares one bandwidth clock in each direction among all of its connections.
- Loss, bursts, and the order of bytes stay with each connection.
- Two connections that each carry 2 MB through a proxy of 2 MB/s finish together in about the time of 4 MB at that rate, not the time of 2 MB.

## Open

- Distinguish the model behaviour names, or remove the names that mislead.
- Other laboratory gaps remain, including a network namespace on Linux, an hour of real programs, and address translation.

## Exact next action

Follow [[handoffs/2026-12-31-real-relays]]: distinguish the model behaviour names that share one effect.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-real-relays]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-real-relays]]
