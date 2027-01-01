---
type: handoff
date: 2026-12-31
status: DONE
tags: [handoff]
---

# Handoff — Peers stay on the imitated lines (2026-12-31)

## Done

- The decided design is recorded on [[src/PudnLab]].
- When a run places proxies between programs, each program on macOS is started so that it may connect only to the ports the laboratory named for it.
- Those ports are the proxy ports of the peers, relays, and directories it was given, and the gateway of its own daemon once that port is known.
- The self test `a program connects only to the ports it was given` reached the allowed port and was refused the other.
- A delayed run of one producer and two consumers passed. Both consumers finished. `sim_network_latency` was 150.623 ms. The connections watched during the run went to the proxy ports. No connection went to a real listen port of another program. The report says programs could connect only to the ports they were given.
- The plain laboratory run passed 1217 checks with 0 failed, and 64 calibration conditions with 0 not as defined. The address sanitizer build ran 1217 checks with 0 failed. The undefined sanitizer build ran 1217 checks with 0 failed. Local tier 1 passed.
- This is one computer, not a physical network.

## Decided

- When a run places proxies between programs, each program on macOS may connect only to the ports the laboratory named for it.
- Linux without a network of its own cannot apply that restriction here.

## Open

- Linux without a network of its own cannot apply that restriction. The bypass stays open there until a network namespace is available.
- GitHub Laboratory on dev stays red until a push.

## Exact next action

Do not push unless asked. After a push, recheck Laboratory, Security, and CodeQL on Linux and macOS.

## Links

[[src/PudnLab]] · [[grammar/c]] · [[CHANGELOG]] · [[00-INDEX]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
