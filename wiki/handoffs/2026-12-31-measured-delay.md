---
type: handoff
date: 2026-12-31
status: DONE
tags: [handoff]
---

# Handoff — Measured delay of a real line (2026-12-31)

## Done

- The decided design of measured delay is recorded on [[src/PudnLab]].
- On a line of 150 ms, `pssl run real-latency-150` printed `sim_network_latency` 150 ms. That is the planned delay.
- A delayed transfer of one producer and one consumer stayed on the proxies.
- A delayed transfer of one producer and two consumers made direct connections between the two consumers, to their real ports.
- The code does this now. A proxy remembers when it read each piece of a stream. When that piece has been written on, the proxy adds the time from the read to the write. The report of real programs prints `sim_network_latency` as the mean of those measured times. The model keeps the planned delay.
- On a line of 150 ms, `pssl run real-latency-150` passed and printed `sim_network_latency` 150.613 ms.
- The calibration condition `sockets: measured delay without conditions` measured 0.0173 ms. The condition `sockets: measured delay of a 15 ms line` measured 16.032 ms.
- The plain laboratory run passed 1213 checks with 0 failed, and 64 calibration conditions with 0 not as defined. The address sanitizer build ran 1213 checks with 0 failed. The undefined sanitizer build ran 1213 checks with 0 failed. Local tier 1 passed.
- The desktop test saves patience 45, reads it back, and refuses 86401. In the running application the patience field showed 45 after that value was saved in the preferences.
- Nothing was committed.

## Decided

- A proxy remembers when it read each piece of a stream. When that piece has been written on, the proxy adds the time from the read to the write.
- The report of real programs prints `sim_network_latency` as the mean of those measured times.
- The model keeps the planned delay.
- The measured delay covers only the bytes that went through the proxy.

## Open

- GitHub Laboratory on dev stays red until a push.
- On macOS, when a run places proxies, programs may connect only to the ports they were given. Linux without a network of its own cannot apply that restriction. That work belongs to [[handoffs/2026-12-31-proxy-bypass]].
- Other laboratory gaps remain, including a network namespace on Linux, a home router, and a physical network.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnLab]] · [[grammar/c]] · [[CHANGELOG]] · [[00-INDEX]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
