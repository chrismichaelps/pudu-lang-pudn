---
type: module
path: "@root/src/Pudn/Storage/Constants/StorageLimits.pudu"
fidelity: Active
domain: "[[seams/BlockStore]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Storage Limits

> /** @Pudn.Storage.Constants.StorageLimits — cache budget defaults, replication bounds, and storage validation codes */

## Purpose

Defines default cache capacity, max replication factor, and `PUDN4xxx` validation codes.

## Interface

### Signatures

```pudu
export const DEFAULT_CACHE_MAX_BYTES: Int
export const DEFAULT_REPLICATION_FACTOR: Int
export const MAX_REPLICATION_FACTOR: Int
export const CODE_BAD_CACHE_BUDGET: Str
export const CODE_BAD_REPLICA_FACTOR: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode cache or replication bounds in storage logic.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Cap replication factor?
  **A:** `MAX_REPLICATION_FACTOR = 16` prevents runaway replication amplification.

## Referenced by

[[src/_MOC]] · [[seams/BlockStore]]
