---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Address translation (2026-12-31)

## Done

- The decided design of address translation is recorded on [[src/PudnLab]].
- The code does this now. A hidden real program listens on an inside port. A translator listens on the outside port and closes every connection that arrives there.
- The laboratory connects to the inside port for its own checks.
- The process scenario `real-translated` passed in 1.57 s. The transfer completed. `sim_translation_refused` was 2. The check `translated` passed: each outside port closed without an answer while the inside port answered.
- `real-relay` passed in 1.47 s and `real-relay-returns` passed in 12.63 s with the same translation on the hidden producer.
- The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined.
- The outside connection is accepted and then closed. The check reads that close. A connect alone succeeds.
- This is address translation on one computer. It is not a home router and not a physical network.

## Decided

- A hidden real program listens on an inside port. A translator listens on the outside port and closes every connection that arrives there.
- The program can still open a connection to a relay. Other programs are not given the inside port.
- The laboratory connects to the inside port for its own checks, to read a descriptor and to ask for what must not be given.
- This is address translation on one computer. It is not a home router and not a physical network.
- The outside connection is accepted and then closed. The check reads that close. A connect alone succeeds.

## Open

- GitHub CI has not been rechecked after these local runs.
- Other laboratory gaps remain, including a network namespace on Linux, an hour of real programs, a home router, and a physical network.
- Simulated networks for circles do not exist yet.

## Exact next action

Follow [[handoffs/2026-12-31-simulated-circles]]: implement the circle model and run the logical scenarios.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-model-behaviours]] · [[handoffs/2026-12-31-real-relays]] · [[handoffs/2026-12-31-simulated-circles]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-model-behaviours]]
- [[handoffs/2026-12-31-simulated-circles]]

