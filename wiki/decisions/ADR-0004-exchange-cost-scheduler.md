---
type: adr
status: ACCEPTED
date: 2026-12-27
tags: [adr]
---

# ADR-0004: Clamped Multi-Factor Exchange Cost Scheduler and Peer Quarantine

## Context

Raw throughput or rarity-only peer selection fails under mixed LAN/site-cache/WAN/origin topologies and degrades catastrophically when a malicious peer serves corrupt blocks.

## Decision

Score every authorized candidate provider via a normalized, clamped expected completion cost (`transfer_time + latency_penalty + queue_penalty + failure_risk + policy_cost + locality_penalty`), dispatch workload policies via a `const` Strategy Factory table, and quarantine any peer reaching `MAX_CORRUPT_STRIKES`.

## Consequences

- Predictable locality-first delivery with automatic origin fallback and immediate isolation of corrupt providers.

## Referenced by

- [[decisions/_MOC]]
- [[domain/Exchange]]
