---
type: module
path: "@root/src/Pudn/Block/Constants/BlockLimits.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Block Limits

> /** @Pudn.Block.Constants.BlockLimits — FastCDC bounds, Merkle domain bytes, and block validation codes */

## Purpose

Centralizes FastCDC min/avg/max defaults, Merkle leaf (`0x00`) and internal-node (`0x01`) prefix octets, and `PUDN2xxx` validation codes.

## Interface

### Signatures

```pudu
export const FASTCDC_MIN_BYTES: Int
export const FASTCDC_AVG_BYTES: Int
export const FASTCDC_MAX_BYTES: Int
export const MERKLE_LEAF_PREFIX: UInt8
export const MERKLE_NODE_PREFIX: UInt8
export const CODE_BAD_BLOCK_SIZE: Str
export const CODE_BAD_FASTCDC_RANGE: Str
export const CODE_BAD_BLOCK_DIGEST: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode Merkle domain bytes or chunk bounds outside this file.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** What FastCDC min/avg/max ratio gives tight chunk variance?
  **A:** `min = avg / 4`, `max = avg * 4` (standard FastCDC 1:4:16 ratio).

## Referenced by

[[src/_MOC]] · [[domain/Block]]
