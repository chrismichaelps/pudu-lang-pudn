---
type: module
path: "@root/src/Pudn/Coding/Erasure/Parity.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
---

# Systematic XOR Erasure Parity (C11 Accelerated)

> /** @Pudn.Coding.Erasure.Parity — C11-accelerated XOR parity encoding and verified single-block erasure recovery */

## Purpose

Provides optional benchmark-driven systematic XOR parity coding powered by `Pudn.Native.Bridge.Accel.xorParity` (64-bit word-wide C11 XOR), allowing recovery of any single lost block in a stripe with mandatory digest verification.

## Interface

### Signatures

```pudu
export type CodingOptions = { stripeSize: Int, enabled: Bool } derives Show, Ord, Encode, Decode
export fn encodeParity(blocks: &Array[Bytes]) -> Fallible[Bytes]
export fn recoverBlock(presentBlocks: &Array[Bytes], parityBlock: &Bytes, expectedDigestHex: Str) -> Fallible[Bytes]
export fn encodeReedSolomon(dataBlocks: &Array[Bytes], parityCount: Int) -> Fallible[Array[Bytes]]
export fn recoverReedSolomon(survivingBlocks: &Array[Bytes], survivingIndices: &Array[Int], expectedDataDigests: &Array[Str], parityCount: Int) -> Fallible[Array[Bytes]]
```

## Algorithm

Folds equal-length blocks with `Accel.xorParity`; recovery XORs `parityBlock` with all `presentBlocks` and verifies the reconstructed block via `Verifier.verifyBlock(expectedDigestHex, &recovered)` before returning it.

## Negative Logic (Prohibited Paths)

- Do NOT return a recovered block that fails `Verifier.verifyBlock`.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** Verify recovered block digest before returning?
  **A:** Yes — prevents multi-loss silent corruption from ever being mistaken for valid recovery.

## Referenced by

[[src/_MOC]] · [[seams/NativeAccel]]
