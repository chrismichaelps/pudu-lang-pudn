---
type: module
path: "@root/src/Pudn/Sync/Constants/SyncLimits.pudu"
fidelity: Active
domain: "[[domain/Feed]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Sync Limits

> /** @Pudn.Sync.Constants.SyncLimits — feed retention bounds and sync validation codes */

## Purpose

Defines max retention window and `PUDN9xxx` validation codes for living data feeds and revisions.

## Interface

### Signatures

```pudu
export const DEFAULT_RETENTION_EVENTS: Int
export const CODE_EMPTY_FEED_ID: Str
export const CODE_BAD_AUTHOR_SEQ: Str
export const CODE_BAD_LOGICAL_CLOCK: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT rely on wall-clock timestamps alone for causal ordering.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Require monotonic `authorSeq >= 1` and `logicalClock >= 1`?
  **A:** Yes — makes genesis vs subsequent events unambiguous.

## Referenced by

[[src/_MOC]] · [[domain/Feed]]
