---
type: architecture
tags: [architecture, moc]
aliases: [Architecture MOC, Governance Dashboard]
---

# Architecture: PUDN Governance Dashboard

PUDN is structured as a 10-layer modular monolith with strict acyclic unit boundaries enforced by `@root/units.toml` and `@root/tools/Dag.pudu`.

## Architecture Pages

| Page | Purpose |
| --- | --- |
| [[architecture/LANGUAGE]] | Canonical architectural vocabulary (Module, Interface, Depth, Seam). |
| [[architecture/LAYERS]] | 10-layer dependency graph, tier hierarchy, and cycle prevention rules. |

## Governance Snapshot

- **Maturity:** STABILIZING (full foundational protocol + reference runtime + conformance suite).
- **Target Depth Distribution:** ≥ 70% DEEP, ≤ 25% MEDIUM, ≤ 5% SHALLOW.
- **Seam Health:** All 6 architectural seams (`Transport`, `BlockStore`, `Discovery`, `Validation`, `NativeAccel`, `PolicyEngine`) tracked at DRIFT 0 (HEALTHY).
- **Cycle Policy:** Zero cycles permitted across units or intra-unit folder tiers (`pudu run tools/Dag.pudu check`).

## Referenced by

- [[00-INDEX]]
- [[architecture/LANGUAGE]]
- [[architecture/LAYERS]]
