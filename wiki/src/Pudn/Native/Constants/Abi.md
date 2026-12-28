---
type: module
path: "@root/src/Pudn/Native/Constants/Abi.pudu"
fidelity: Active
domain: "[[seams/NativeAccel]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.80
depth_status: DEEP
tags: [module, deep]
aliases: [Abi]
---

# Native ABI Constants

> /** @Pudn.Native.Constants.Abi — C11 accelerator library path, ABI version, and status codes */

## Purpose

Defines the expected C11 ABI version, shared library path, maximum staging buffer size, and native error code constants.

## Interface

### Signatures

```pudu
export const EXPECTED_ABI_VERSION: Int
export const ACCEL_DYLIB_PATH: Str
export const MAX_STAGE_BYTES: Int
export const RC_OK: Int
export const RC_INVALID_ARG: Int
export const RC_OVERFLOW: Int
export const RC_ALLOC_FAILED: Int
export const RC_AUTH_FAILED: Int
```

## Algorithm

Pure `export const` declarations matching `native/pudn_accel/include/pudn_accel.h` (ABI version 5).

## Negative Logic (Prohibited Paths)

- Do NOT hardcode ABI version or native error codes in `Accel.pudu`.

## Depth

DEPTH 0.80 (DEEP).

## Grill Log

- **Q:** How should ABI mismatch be handled?
  **A:** `Accel.isAvailable()` returns `false` on ABI mismatch and falls back transparently to pure Pudu.

## Referenced by

[[src/_MOC]] · [[seams/NativeAccel]] · [[src/Pudn/Native/Bridge/Accel]]
