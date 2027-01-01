---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Model behaviours (2026-12-31)

## Done

- The decided design of the laboratory model behaviours is recorded on [[src/PudnLab]].
- The code now gives each of these names its own effect.
- The simulated scenario `hostile-corrupt` passed, with 5 events `integrity.refused`.
- The simulated scenario `hostile-substitute` passed. The model marks the answer as the content of another block and keeps the asked number. The run recorded 5 events `integrity.other`. The model marks a substitute answer as the content of another block; it does not carry real bytes.
- The new simulated scenario `hostile-truncate` passed. The answer is half the block. The run recorded 5 events `integrity.short`.
- The simulated scenario `hostile-malformed` passed, with 5 events `protocol.not_opened`.
- The simulated scenario `hostile-replay` passed. The first block answer is kept, and a later answer repeats the earlier count. The run recorded 5 events `protocol.out_of_order`.
- The simulated scenario `hostile-false-offer` passed. It still claims every block and answers empty.
- The simulated scenario `sybil-crowd` passed. `sim_transfer_completed` was 10. Sybil no longer answers empty on purpose and no longer claims blocks it does not have. Many names still share one address.
- The simulated scenario `corrupt-relay` passed.
- The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined.
- The self test identity case still uses substitute with a peer that does not verify, and that case passed.
- These are simulated runs, not real programs and not a physical network.

## Decided

- `corrupt` still sends a damaged block. A peer that verifies refuses it.
- `substitute` answers with the content of another block under the asked number. The model marks a substitute answer as the content of another block; it does not carry real bytes. A peer that verifies refuses it. A peer that does not verify can keep it, and the finished copy can differ from the object.
- `truncate` answers with a block cut short. A peer that checks the length refuses it. A peer that does not verify can keep it.
- `malformed` still sends a frame that breaks the rules.
- `replay` sends a sealed frame a second time, with the count already used. The receiver ends the line as out of order. The first answer of a replay source is the block itself.
- `false-offer` still claims every block and answers empty.
- `sybil` still gives many names one address. It no longer answers empty on purpose, and it no longer claims blocks it does not have.
- These are model behaviours. They are not a measurement of real programs.

## Open

- GitHub CI has not been rechecked after the real-relay local runs, and it has not been rechecked after these local simulated runs.
- Other laboratory gaps remain, including a network namespace on Linux, an hour of real programs, and address translation.

## Exact next action

Follow [[handoffs/2026-12-31-address-translation]]: implement the translator and run the scenario with real programs.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-real-relays]] · [[handoffs/2026-12-31-shared-proxy-bandwidth]] · [[handoffs/2026-12-31-address-translation]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-real-relays]]
- [[handoffs/2026-12-31-address-translation]]
