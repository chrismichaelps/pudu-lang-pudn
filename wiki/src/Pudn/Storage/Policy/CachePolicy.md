---
type: module
path: "@root/src/Pudn/Storage/Policy/CachePolicy.pudu"
fidelity: Active
domain: "[[seams/BlockStore]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Cache Eviction & Failure-Domain Policies

> /** @Pudn.Storage.Policy.CachePolicy — eviction strategies and failure-domain hierarchy via Factory tables */

## Purpose

Defines `EvictionKind` (`Lru`, `Lfu`, `Ttl`, `CostAware`, `Pinned`) and `FailureDomainKind` (`Node`, `Rack`, `Site`, `Region`, `Provider`) dispatched through `const` Factory tables.

## Interface

### Signatures

```pudu
export type EvictionKind = | Lru | Lfu | Ttl | CostAware | Pinned derives Show, Ord, Encode, Decode
export type EvictionSpec = { name: Str, evictsUnpinned: Bool, usesFrequency: Bool, usesExpiry: Bool } derives Show, Ord, Encode, Decode
export type FailureDomainKind = | Node | Rack | Site | Region | Provider derives Show, Ord, Encode, Decode
export type FailureDomainSpec = { name: Str, isolationRank: Int } derives Show, Ord, Encode, Decode
export fn evictionSpec(kind: EvictionKind) -> EvictionSpec
export fn domainSpec(kind: FailureDomainKind) -> FailureDomainSpec
```

## Algorithm

Looks up `EvictionKind` and `FailureDomainKind` in module-level `const` Factory tables.

## Negative Logic (Prohibited Paths)

- Do NOT branch on eviction or failure-domain kinds with if-ladders.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Should `Pinned` policy refuse eviction of pinned entries even under memory pressure?
  **A:** Yes — `Pinned` entries are never evicted until explicitly unpinned; if budget is full of pinned entries, return `Error.ResourceExhausted`.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Storage/Cache/TenantCache]]
