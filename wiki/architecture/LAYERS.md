---
type: architecture
tags: [architecture]
aliases: [Layers, Dependency Graph]
---

# PUDN Dependency Graph Layers

Every unit in `@root/units.toml` occupies a single numeric rank. A unit at rank $r$ may only depend on units at rank $\le r$, and never cyclically. Within each unit, folders form strict dependency tiers listed lowest-first.

| Rank | Layer | Units |
| --- | --- | --- |
| 0 | Foundation | `core` (`Pudn.Core`), `native` (`Pudn.Native`), `observability` (`Pudn.Observability`) |
| 1 | Security and identity | `security` (`Pudn.Security`) |
| 2 | Block and object model | `block` (`Pudn.Block`), `object` (`Pudn.Object`) |
| 3 | Storage and replication | `storage` (`Pudn.Storage`) |
| 4 | Transport and wire protocol | `transport` (`Pudn.Transport`) |
| 5 | Discovery and routing | `discovery` (`Pudn.Discovery`) |
| 6 | Exchange, streaming, and synchronization | `exchange` (`Pudn.Exchange`), `stream` (`Pudn.Stream`), `sync` (`Pudn.Sync`) |
| 7 | Control plane and multi-tenancy | `control` (`Pudn.Control`) |
| 8 | Coding acceleration | `coding` (`Pudn.Coding`) |
| 9 | Entry facade | `entry` (`Pudn`) |

## Workspace Package Graph

| Package | Path | Native Artifact | Depends On |
| --- | --- | --- | --- |
| `Pudn` | `packages/core` | `libpudn_accel` (ABI 6, `.dylib`/`.so`) | None |
| `PudnPlayer` | `packages/player` | `libpudn_player` (ABI 6), `pudn_player`, `pudn_node` | None |
| `PudnSdk` | `packages/sdk` | `libpudn_sdk` (ABI 8, `.dylib`/`.so`), `pudn` command, `@chrismichaelps/pudn` (JavaScript) | `Pudn`, `PudnPlayer` |
| `PudnDesktop` | `packages/desktop` | `pudn_open` (files opened from the system, bound by `PudnDesktop.Native.Opened`); `pudn_webview` (`libpudn_webview`, ABI 1) remains in the tree and is not imported by the entry point | None |

## SDK Module Order

Inside `packages/sdk`, modules depend in this order (lowest first):

1. `PudnSdk.Problem`
2. `PudnSdk.Model`
3. `PudnSdk.Native.Engine`
4. `PudnSdk.Session` and `PudnSdk.Relay`
5. `PudnSdk`

`PudnSdk.Client` depends on `PudnSdk.Model` and `PudnSdk.Problem` only.

## Referenced by

- [[architecture/_MOC]]
- [[grammar/pudu]]
- [[subsystems/_MOC]]
