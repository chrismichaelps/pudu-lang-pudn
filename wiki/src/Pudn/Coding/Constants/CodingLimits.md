---
type: module
path: "@root/src/Pudn/Coding/Constants/CodingLimits.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Coding Limits

> /** @Pudn.Coding.Constants.CodingLimits — parity stripe bounds and coding validation codes */

## Purpose

Defines min/max stripe block counts and validation codes for optional systematic XOR erasure coding.

## Interface

### Signatures

```pudu
export const MIN_STRIPE_BLOCKS: Int
export const MAX_STRIPE_BLOCKS: Int
export const MAX_PARITY_SHARDS: Int
export const AUTO_COMPRESS_MAX_ENTROPY: Int
export const CODE_BAD_STRIPE: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode stripe bounds in `Parity.pudu`.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Require at least 2 data blocks per parity stripe?
  **A:** Yes — `MIN_STRIPE_BLOCKS = 2`, `MAX_STRIPE_BLOCKS = 64`.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Coding/Erasure/Parity]]
