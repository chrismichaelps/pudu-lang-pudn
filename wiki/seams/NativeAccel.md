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

CRITICAL — optional cross-platform C11 FFI boundary (`libpudn_accel.dylib` on macOS, `libpudn_accel.so` on Linux, ABI 6) with transparent pure-Pudu fallback for FastCDC chunking, FIPS 180-4 SHA-256, domain-separated Merkle trees, RFC 4231 HMAC-SHA256, RFC 5869 HKDF-SHA256, RFC 8439 ChaCha20-Poly1305 AEAD, RFC 7748 X25519, RFC 8032 Ed25519, Cauchy Reed-Solomon multi-erasure coding, bounded LZ77 compression, WGS-84 Haversine distance, Bloom filters, and custody bitmaps.

## Health

DRIFT 0 (HEALTHY). ABI version (`6`) is checked before any native call; verified continuously under strict UBSan, ASan (Linux CI), `libFuzzer`, `dudect` Welch t-test (`|t| = 2.11`), and CodeQL.

## Referenced by

- [[seams/_MOC]]
- [[grammar/c]]
- [[decisions/ADR-0002-c11-native-accelerator]]
