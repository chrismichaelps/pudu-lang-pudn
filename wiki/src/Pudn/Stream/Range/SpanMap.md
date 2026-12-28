---
type: module
path: "@root/src/Pudn/Stream/Range/SpanMap.pudu"
fidelity: Active
domain: "[[domain/Stream]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
---

# Progressive Byte-Range & Block Mapper

> /** @Pudn.Stream.Range.SpanMap — maps arbitrary byte ranges to required blocks and verified readable spans */

## Purpose

Maps requested `[offset, offset + length)` ranges onto the exact overlapping `BlockEntry` indices in a `Manifest` and reports which blocks are already verified and readable in `BlockStore`.

## Interface

### Signatures

```pudu
export type ByteRange = { offset: Int, length: Int } derives Show, Ord, Encode, Decode
export type AvailabilityReport = { totalBlocks: Int, verifiedBlocks: Int, verifiedBytes: Int, isComplete: Bool } derives Show, Ord, Encode, Decode
export fn blocksForRange(manifest: &Manifest, range: &ByteRange) -> Fallible[Array[BlockEntry]]
export fn availability(manifest: &Manifest, store: &BlockStore, tenantId: Str) -> AvailabilityReport
```

## Algorithm

Iterates `manifest.blocks` to select all blocks intersecting `[offset, offset + length)` and queries `Stores.hasBlock` to separate verified readable bytes from total object size.

## Negative Logic (Prohibited Paths)

- Do NOT include unverified blocks in `verifiedBlocks` or `verifiedBytes`.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Clamp `offset + length` or reject out-of-bounds ranges?
  **A:** Reject `offset < 0`, `length <= 0`, or `offset >= totalSize` with `Error.OutOfBounds`; clamp end at `manifest.totalSize` for clean EOF reads.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Stream/Reader/ProgressiveReader]]
