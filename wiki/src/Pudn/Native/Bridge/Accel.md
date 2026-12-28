---
type: module
path: "@root/src/Pudn/Native/Bridge/Accel.pudu"
fidelity: Active
domain: "[[seams/NativeAccel]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/NativeAccel]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
aliases: [Accel]
---

# Native Accelerator Bridge

> /** @Pudn.Native.Bridge.Accel — C11 FFI bridge for FastCDC, SHA-256, Merkle hashing, and XOR parity */

## Purpose

Wraps `@root/native/pudn_accel/libpudn_accel.dylib` behind safe, bounds-checked Pudu functions with automatic pure-Pudu fallback when the native library is absent or ABI-incompatible.

## Interface

### Signatures

```pudu
export type AccelInfo = { available: Bool, abiVersion: Int, engineName: Str } derives Show, Ord, Encode, Decode
export fn isAvailable() -> Bool
export fn info() -> AccelInfo
export fn fastCdcCut(data: &Bytes, startOffset: Int, minSize: Int, avgSize: Int, maxSize: Int) -> Int
export fn xorParity(left: &Bytes, right: &Bytes) -> Fallible[Bytes]
export fn sha256Bytes(data: &Bytes) -> Bytes
export fn gf256MulAdd(accum: &Bytes, input: &Bytes, coeff: Int) -> Fallible[Bytes]
export fn gf256Inv(value: Int) -> Int
export fn constantTimeEqual(left: &Bytes, right: &Bytes) -> Bool
export fn bloomInit(bitCount: Int) -> Fallible[()]
export fn bloomInsert(item: &Bytes) -> Fallible[()]
export fn bloomContains(item: &Bytes) -> Bool
export type HardwareTier = | ConstrainedEdge | StandardNode | HighThroughput derives Show, Ord, Encode, Decode
export type HardwareTierSpec = { name: Str, blockBytes: Int, maxConcurrentRequests: Int, lookaheadBlocks: Int, maxBufferBytes: Int } derives Show, Ord, Encode, Decode
export type HostHardware = { cpuCores: Int, ramBytes: Int, hasNeon: Bool, hasArmCrypto: Bool, hasUnifiedMemory: Bool, tier: HardwareTier, tuning: HardwareTierSpec } derives Show, Ord, Encode, Decode
export fn hardwareTierSpec(tier: HardwareTier) -> HardwareTierSpec
export fn hostHardware() -> HostHardware
export fn custodyInit(blockCount: Int) -> Fallible[()]
export fn custodyAckRange(startIdx: Int, count: Int) -> Fallible[()]
export fn custodyIsAcked(index: Int) -> Bool
export fn custodyAckedCount() -> Int
export fn hmacSha256(key: &Bytes, message: &Bytes) -> Fallible[Bytes]
export fn hkdfSha256(ikm: &Bytes, salt: &Bytes, contextInfo: &Bytes, outLen: Int) -> Fallible[Bytes]
export fn aeadSeal(key: &Bytes, nonce: &Bytes, aad: &Bytes, plaintext: &Bytes) -> Fallible[Bytes]
export fn aeadOpen(key: &Bytes, nonce: &Bytes, aad: &Bytes, ciphertextAndTag: &Bytes) -> Fallible[Bytes]
export fn rsEncodeParity(dataShards: &Array[Bytes], parityCount: Int) -> Fallible[Array[Bytes]]
export fn rsReconstruct(survivingShards: &Array[Bytes], survivingIndices: &Array[Int], dataCount: Int, parityCount: Int) -> Fallible[Array[Bytes]]
export fn compressibilityScore(data: &Bytes) -> Int
export fn lzCompress(data: &Bytes) -> Fallible[Bytes]
export fn lzDecompress(compressed: &Bytes, maxOutputBytes: Int) -> Fallible[Bytes]
export fn geoDistanceMeters(lat1E6: Int, lon1E6: Int, lat2E6: Int, lon2E6: Int) -> Fallible[Int]
export fn geoQuantizeE6(coordE6: Int, gridE6: Int) -> Fallible[Int]
```

## Algorithm

1. `isAvailable()` verifies `Io.exists(Abi.ACCEL_DYLIB_PATH)` and checks `pudn_accel_abi_version() == Abi.EXPECTED_ABI_VERSION`.
2. `fastCdcCut` stages bytes into the C11 Gear-hash FastCDC scanner when native is available; otherwise executes the identical Gear-hash scan in pure Pudu so cut points are bit-for-bit deterministic across both engines.
3. `xorParity` executes 64-bit word-wide XOR in C11 when native is available; otherwise executes byte-wise XOR in pure Pudu.
4. `sha256Bytes` computes FIPS 180-4 SHA-256 via `sha256Of`.

## Negative Logic (Prohibited Paths)

- Do NOT call `unsafe(foreign)` without checking `isAvailable()` and buffer bounds first.
- Do NOT allow C11 and Pudu fallback to produce different FastCDC cut points or parity bytes.

## Depth

DEPTH 0.86 (DEEP). Hides foreign ABI marshalling, staging, and fallback behind three clean calls.

## Grill Log

- **Q:** Should `fastCdcCut` produce identical boundaries whether running on C11 or pure Pudu?
  **A:** Yes — deterministic chunking across native and fallback paths guarantees identical manifests and Merkle roots on every platform.

## Referenced by

[[src/_MOC]] · [[seams/NativeAccel]] · [[decisions/ADR-0002-c11-native-accelerator]]
