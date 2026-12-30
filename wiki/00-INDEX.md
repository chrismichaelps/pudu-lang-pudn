---
type: index
tags: [moc, index]
aliases: [Index, Front Door]
---

# PUDN (Pudu Data Network): Index

The front door to the PUDN architectural vault. Code is a faithful projection of this vault across the 4-package Pudu workspace (`packages/core`, `packages/player`, `packages/sdk`, `packages/desktop`), mirrored under `wiki/src/`.

## Maps of Content

| Map | Contents |
| --- | --- |
| [[src/_MOC]] | Workspace source mirrors (`Pudn`, `PudnPlayer`, `PudnSdk`, `PudnDesktop`), and the laboratory [[src/PudnLab]]. |
| [[architecture/_MOC]] | Canonical vocabulary, dependency layers, and quality dashboard. |
| [[domain/_MOC]] | Domain glossary: canonical PUDN concepts (`Object`, `Manifest`, `PudnFile`, `Block`, `Peer`, `Exchange`, `Feed`, `Stream`, `Tenant`, `Drop`, `Contact`). |
| [[seams/_MOC]] | Seam registry with capacity, lifecycle, and drift tracking. |
| [[subsystems/_MOC]] | Bounded contexts across the 10 PUDN layers, and the device circles of sending ([[subsystems/Circles]]). |
| [[decisions/_MOC]] | Architecture Decision Records (ADRs). |

## Governance pages

| Page | Purpose |
| --- | --- |
| [[grammar/pudu]] | Pudu 0.1.6 linguistic DNA shard and prohibited patterns. |
| [[grammar/c]] | C11 native accelerator linguistic DNA shard and ABI rules. |
| [[CHANGELOG]] | Temporal ledger of logic deltas. |
| [[handoffs/2026-12-28-security-program-sync]] | Current security program (P0–P5) and monorepo continuity handoff. |

## Referenced by

- [[architecture/_MOC]]
- [[domain/_MOC]]
- [[seams/_MOC]]
- [[src/_MOC]]
