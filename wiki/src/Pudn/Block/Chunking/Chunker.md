---
type: module
path: "@root/src/Pudn/Block/Chunking/Chunker.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
---

# Block Chunker (Strategy Factory)

> /** @Pudn.Block.Chunking.Chunker — fixed-size, FastCDC content-defined, format-aware, and application-defined chunking */

## Purpose

Partitions arbitrary byte payloads into bounded, digest-tagged `BlockSlice` records using a Strategy Factory keyed by `ChunkingKind`, delegating `ContentDefined` cuts to `Pudn.Native.Bridge.Accel.fastCdcCut`.

## Interface

### Signatures

```pudu
export type ChunkingKind = | FixedSize | ContentDefined | FormatAware | ApplicationDefined derives Show, Ord, Encode, Decode
export type ChunkingSpec = { name: Str, deterministicRandomAccess: Bool, deduplicationFriendly: Bool } derives Show, Ord, Encode, Decode
export type ChunkOptions = { kind: ChunkingKind, blockSize: Int, minSize: Int, avgSize: Int, maxSize: Int, customBoundaries: Array[Int] } derives Show, Ord, Encode, Decode
export type BlockSlice = { index: Int, offset: Int, length: Int, digestHex: Str, payload: Bytes }
export fn strategySpec(kind: ChunkingKind) -> ChunkingSpec
export fn defaultFixed(blockSize: Int) -> ChunkOptions
export fn defaultFastCdc(minSize: Int, avgSize: Int, maxSize: Int) -> ChunkOptions
export fn chunkBytes(data: &Bytes, options: &ChunkOptions) -> Fallible[Array[BlockSlice]]
export fn digestBlock(payload: &Bytes) -> Str
```

## Algorithm

Validates `options` bounds, slices `data` according to `options.kind` (FastCDC calls `Accel.fastCdcCut`), and hashes each block with domain-separated `SHA256(DOMAIN_BLOCK || "|" || payload)`.

## Negative Logic (Prohibited Paths)

- Do NOT emit zero-length chunks for non-empty payloads.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** What does `chunkBytes` return for an empty 0-byte payload?
  **A:** An empty `Array[BlockSlice]` (`[]`), which pairs cleanly with `Merkle.buildRoot([]) == DOMAIN_MERKLE_EMPTY` digest.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Block/Merkle/Tree]]
