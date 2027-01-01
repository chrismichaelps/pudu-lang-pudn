---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Real relays (2026-12-31)

## Done

- The design of two process scenarios for real relays is recorded on [[src/PudnLab]].
- The laboratory already starts every relay participant and passes every relay address.
- The scenario files `packages/lab/scenarios/network/real-relays.json` and `packages/lab/scenarios/recovery/real-relay-failover.json` exist. `pssl scenario check` accepted both.
- `pssl run real-relays` passed in 1.88 s, in process mode, with real process evidence.
- `pssl run real-relay-failover` passed in 4.89 s. The run started 4 programs. At about 1.88 s a fault stopped one relay. The transfer completed at about 3.52 s with 8388608 bytes. The other relay stayed until the end.
- These runs were on one computer. They are not evidence of a physical network.

## Decided

- A process scenario `real-relays` starts two real PUDN relays, a hidden producer, and a hidden consumer. Both programs are given both relay addresses. The transfer must complete and the bytes must verify.
- A process scenario `real-relay-failover` starts two real relays and stops one of them during the transfer. The transfer must still complete.
- These scenarios use the laboratory path that already starts every relay participant and passes every relay address. They are not evidence of a physical network.

## Open

- GitHub CI has not been rechecked after these local runs.
- Distinguish the model behaviour names that share one effect.
- Other laboratory gaps remain, including a network namespace on Linux, an hour of real programs, and address translation.

## Exact next action

Follow [[handoffs/2026-12-31-model-behaviours]]: change the model so each name has its own effect, then run the hostile scenarios and the laboratory self test.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-shared-proxy-bandwidth]] · [[handoffs/2026-12-31-model-behaviours]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-shared-proxy-bandwidth]]
- [[handoffs/2026-12-31-model-behaviours]]
