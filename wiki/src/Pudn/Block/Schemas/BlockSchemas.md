---
type: module
path: "@root/src/Pudn/Block/Schemas/BlockSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Block Validation Schemas

> /** @Pudn.Block.Schemas.BlockSchemas — fluent validation schemas for chunking options */

## Purpose

Validates `ChunkOptions` boundaries through `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn chunkOptionsSchema() -> Validator.Validator[ChunkOptions]
export fn enforceChunkOptions(options: &ChunkOptions) -> Fallible[ChunkOptions]
```

## Algorithm

Checks `blockSize`, `minSize <= avgSize <= maxSize`, and `[MIN_BLOCK_BYTES, MAX_BLOCK_BYTES]` limits.

## Negative Logic (Prohibited Paths)

- Do NOT silently clamp invalid chunk options; refuse them.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Allow smaller block sizes in unit tests?
  **A:** `ChunkOptions` allows `[64, MAX_BLOCK_BYTES]` while `DEFAULT_BLOCK_BYTES` is 256 KiB, enabling fast deterministic fixtures while still bounding every block.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
