---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Simulated circles (2026-12-31)

## Done

- The decided design of simulated circles is recorded on [[src/PudnLab]].
- The code does this now. A logical scenario may use the topology circle, one keeper, and members. It needs no producer.
- Joins and lists cross a line with the delay and loss of the scenario. A lost message is sent again after 1 s.
- `pssl scenario check` accepted the four scenarios.
- The simulated scenario `circle-meet` passed: 3 members learned the list and 0 joins were refused.
- The simulated scenario `circle-wrong-code` passed: 2 members learned the list and 1 join was refused.
- The simulated scenario `circle-loss` passed with loss 0.2: 3 members learned the list and 0 joins were refused. The run did not record how many messages were lost.
- The simulated scenario `circle-full` passed: 31 members learned the list and 1 join was refused. A circle holds at most 32 devices, the keeper included.
- The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined.
- This is a model. No socket was opened and no PUDN program ran.

## Decided

- A logical scenario may use the topology circle, one keeper, and members. It needs no producer.
- Joins and lists cross a line with the delay and loss of the scenario. A lost message is sent again after 1 s.
- A member that joins with the circle is added, and every member learns the list. A member that uses another code is refused.
- A circle holds at most 32 devices, the keeper included.
- The metrics are `sim_circle_members` and `sim_circle_refused`.
- This is a model. No socket was opened and no PUDN program ran.

## Open

- GitHub CI has not been rechecked after the address-translation local runs.
- `real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network.
- Other laboratory gaps remain, including a network namespace on Linux, a home router, and a physical network.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-address-translation]] · [[handoffs/2026-12-31-hour-of-real-programs]] · [[subsystems/Circles]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-address-translation]]
- [[handoffs/2026-12-31-hour-of-real-programs]]
