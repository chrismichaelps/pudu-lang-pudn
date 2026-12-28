---
type: seam
capacity: CRITICAL
capacity_score: 7
lifecycle: CRITICAL
drift_score: 0
drift_status: HEALTHY
production_adapters: 2
change_freq_per_quarter: 2
tags: [seam, critical]
---

# NativeAccel (seam)

## Classification

CRITICAL — optional C11 FFI boundary (`libpudn_accel.dylib`) with transparent pure-Pudu fallback for FastCDC chunking, SHA-256, Merkle hashing, and XOR parity.

## Health

DRIFT 0 (HEALTHY). ABI version is checked before any native call.

## Referenced by

- [[seams/_MOC]]
- [[grammar/c]]
- [[decisions/ADR-0002-c11-native-accelerator]]
