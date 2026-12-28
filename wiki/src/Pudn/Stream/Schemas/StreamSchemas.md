---
type: module
path: "@root/src/Pudn/Stream/Schemas/StreamSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Stream Validation Schemas

> /** @Pudn.Stream.Schemas.StreamSchemas — fluent validation schemas for stream options */

## Purpose

Validates `StreamOptions` lookahead and buffer budget bounds via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn streamOptionsSchema() -> Validator.Validator[StreamOptions]
export fn enforceStreamOptions(options: &StreamOptions) -> Fallible[StreamOptions]
```

## Algorithm

Checks `lookaheadBlocks` in `[0, MAX_LOOKAHEAD_BLOCKS]` and `maxBufferBytes > 0`.

## Negative Logic (Prohibited Paths)

- Do NOT allow unbounded lookahead or zero buffer budgets.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Allow `lookaheadBlocks == 0` for strict on-demand range reads?
  **A:** Yes — `0` disables speculative prefetch cleanly.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
