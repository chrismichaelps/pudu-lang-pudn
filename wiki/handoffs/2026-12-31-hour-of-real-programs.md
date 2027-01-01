---
type: handoff
date: 2026-12-31
status: DONE
tags: [handoff]
---

# Handoff — An hour of real programs (2026-12-31)

## Done

- The decided design of an hour of real programs is recorded on [[src/PudnLab]].
- The code does this now. A process scenario in the category long-running keeps its programs until the timeout, even after the fetches have finished.
- The scenario `real-hour` exists. `pssl scenario check` accepted it as process tier 4.
- `pssl run real-hour` started at 2027-01-01T01:30:24Z and ended at 2027-01-01T02:30:25Z. The command ran for 3601043 ms and exited 0.
- Verdict: passed. Fidelity: process. Category: long-running. Seed: 1.
- Fingerprint: `ba7f09bc85522865718966fc1199bab8b0d05ae67eb499809acdd71bd6a248bf`.
- Trace: `e56f5b21e4461585d700357fa356a03b2712a1220a62b7f86c2700f18a0e270c`.
- Checks that passed, all real process: authorized (4 requests without a right, 0 served, 0 programs did not answer); expect `sim_transfer_completed` (measured 1, wanted at least 1); verified-only (0 spoiled answers, 0 finished copies hold one); identity (1 copy compared byte for byte, 0 differ); recovers (1 of 1 participants have the object); within-limits (0 programs ended for using more than allowed); stays-alive (0 programs crashed); leaves-nothing (0 programs still ran after the end, 0 ports still answered, 0 programs had left their group).
- Metrics: 2 participants, 2 programs, 0 restarts, 0 failures, 1 transfer completed, 2097152 verified bytes, transfer duration 254.386 ms, process CPU 2.98407 seconds, memory 2916352 bytes, 7 file descriptors, 0 integrity failures, 0 resource limit violations.
- The report says all programs ran on one computer. Lines between them were imitated by the laboratory, so this is no measurement of a physical network.
- This is one computer, not a physical network.
- GitHub Laboratory on dev stays red until a push. Nothing was committed.

## Decided

- A process run ends when every fetch has finished. A transfer of a few seconds is therefore not an hour of real programs.
- A process scenario in the category long-running keeps its programs until the timeout, even after the fetches have finished.
- The scenario `real-hour` starts one real producer and one real consumer, with a timeout of one hour. The transfer must complete, and the programs must stay within their limits for the hour.
- This is one computer, not a physical network.

## Open

- GitHub Laboratory on dev stays red until a push.
- Other laboratory gaps remain, including a network namespace on Linux, a home router, and a physical network.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnLab]] · [[handoffs/2026-12-31-simulated-circles]] · [[grammar/c]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[handoffs/2026-12-31-simulated-circles]]
- [[handoffs/2026-12-31-native-unreachable]]
