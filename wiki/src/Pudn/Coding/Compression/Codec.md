---
type: module
path: "@root/src/Pudn/Coding/Compression/Codec.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [CompressionCodec, LzCodec]
---

# Adaptive Block Compression & Bomb Guard

> /** @Pudn.Coding.Compression.Codec — entropy-guided LZ block compression and decompression bomb protection */

## Purpose

Provides adaptive per-block compression backed by native C11 `pudn_accel_compressibility_score`, `pudn_accel_lz_compress`, and `pudn_accel_lz_decompress`. Automatically skips compression on already-compressed or encrypted high-entropy data and enforces strict output caps to defeat decompression bombs.

## Interface

### Signatures

```pudu
export type CompressionKind = | NoCompression | LzFast | AutoAdaptive derives Show, Ord, Encode, Decode
export type CompressionSpec = { name: Str, attemptLz: Bool, checkEntropy: Bool } derives Show, Ord, Encode, Decode
export type CompressedBlock = {
  algorithm: CompressionKind,
  compressed: Bool,
  originalLength: Int,
  entropyPermille: Int,
  payload: Bytes
}
export fn compressionSpec(kind: CompressionKind) -> CompressionSpec
export fn compressBlock(kind: CompressionKind, data: &Bytes) -> Fallible[CompressedBlock]
export fn decompressBlock(block: &CompressedBlock, maxOutputBytes: Int) -> Fallible[Bytes]
```

## Algorithm

1. Looks up `CompressionKind` in `const COMPRESSION_SPECS` Factory table.
2. When `AutoAdaptive`, probes `Accel.compressibilityScore(data)`; if entropy >= `CodingLimits.AUTO_COMPRESS_MAX_ENTROPY` or compressed output is not strictly smaller than input, stores uncompressed bytes with `compressed: false`.
3. `decompressBlock` enforces `maxOutputBytes` before expanding and returns `Error.ResourceExhausted` if the payload attempts to exceed the bomb cap.

## Negative Logic (Prohibited Paths)

- Do NOT decompress without an explicit `maxOutputBytes` cap.
- Do NOT expand incompressible encrypted/media payloads to larger sizes under `AutoAdaptive`.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** What entropy threshold skips compression in `AutoAdaptive`?
  **A:** `850` permille (6.8 bits/byte) — avoids wasting CPU on encrypted envelopes or video/audio codecs while compressing text, telemetry, JSON, and model metadata.

## Referenced by

[[src/_MOC]] · [[seams/NativeAccel]] · [[src/Pudn/Coding/Constants/CodingLimits]]
