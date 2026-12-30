---
type: subsystem
tags: [subsystem, moc]
aliases: [Subsystems MOC]
---

# Subsystems (Bounded Contexts)

| Subsystem | Layers | Units |
| --- | --- | --- |
| Foundation & Telemetry | 0 | `core`, `native`, `observability` |
| Trust & Security | 1 | `security` |
| Verified Data Model | 2 | `block`, `object` |
| Storage & Persistence | 3 | `storage` |
| Network & Routing | 4–5 | `transport`, `discovery` |
| Data Plane Engines | 6 | `exchange`, `stream`, `sync` |
| Governance & Acceleration | 7–8 | `control`, `coding` |
| Public Facade | 9 | `entry` |

The sending subsystem sits in the SDK rather than in these layers. Its pages are [[subsystems/Circles]] and [[src/PudnSdk/Sending]].

## Referenced by

- [[00-INDEX]]
- [[architecture/LAYERS]]
