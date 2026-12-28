---
type: module
path: "@root/src/Pudn/Stream/Constants/StreamLimits.pudu"
fidelity: Active
domain: "[[domain/Stream]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Stream Limits

> /** @Pudn.Stream.Constants.StreamLimits — lookahead window bounds, buffer caps, and stream validation codes */

## Purpose

Defines max lookahead blocks, default buffer cap, and `PUDN8xxx` validation codes.

## Interface

### Signatures

```pudu
export const MAX_LOOKAHEAD_BLOCKS: Int
export const DEFAULT_MAX_BUFFER_BYTES: Int
export const CODE_BAD_LOOKAHEAD: Str
export const CODE_BAD_BUFFER_BUDGET: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT allow unbounded speculative prefetching.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Cap lookahead window at `MAX_LOOKAHEAD_BLOCKS = 32`?
  **A:** Yes — bounds memory strictly to the active window, independent of total object size.

## Referenced by

[[src/_MOC]] · [[domain/Stream]]
