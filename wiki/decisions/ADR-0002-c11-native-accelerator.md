---
type: adr
status: ACCEPTED
date: 2026-12-27
tags: [adr]
---

# ADR-0002: Senior C11 Native FFI Accelerator with Pure-Pudu Fallback

## Context

Byte-oriented data-plane paths (FastCDC Gear rolling-hash chunking, bulk SHA-256 hashing, Merkle batch root computation, and erasure coding) benefit from compiled C11 execution with hardware SIMD and cryptographic instructions.

## Decision

Provide `@root/native/pudn_accel/pudn_accel.c` compiled to `libpudn_accel.dylib` with a versioned C ABI (`EXPECTED_ABI_VERSION = 1`), zero-UB bounds checking, unrolled SHA-256, 256-entry Gear FastCDC table, and 64-bit word-wide XOR parity. Wrap it behind `Pudn.Native.Bridge` which transparently falls back to pure Pudu when the shared library is unavailable.

## Consequences

- Native C11 speed on hot paths while keeping 100% portability and zero mandatory build-time coupling.

## Referenced by

- [[decisions/_MOC]]
- [[seams/NativeAccel]]
- [[grammar/c]]
