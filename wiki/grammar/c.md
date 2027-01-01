---
type: grammar
language: C11
version: "ISO/IEC 9899:2011"
tags: [grammar]
aliases: [C Grammar, Native C11 Laws]
---

# Grammar: C11 Native Accelerator

Sovereign syntax, modular layout, and safety laws for `@root/native/pudn_accel/`.

## Modular Directory Layout

Never accumulate unrelated C kernels into a single monolithic file. Partition by responsibility:

- `include/pudn_accel.h` — public C11 ABI contract (versioned symbols and return codes).
- `include/pudn_internal.h` — internal staging arena and shared inline helpers.
- `src/core/staging.c` — cache-line aligned bounded staging buffers (`stage_a`, `stage_b`, `output`), output length query, and ABI version export.
- `src/core/hw_probe.c` — live CPU core count, RAM probe, SIMD/crypto feature bitmask, and adaptive tier classification.
- `src/chunking/fastcdc.c` — 256-entry SplitMix64 Gear rolling-hash FastCDC scanner.
- `src/crypto/sha256.c` — hardware-accelerated FIPS 180-4 SHA-256 and single-call domain-separated Merkle batch root.
- `src/crypto/envelope.c` — constant-time byte equality preventing timing side-channels.
- `src/crypto/aead.c` — RFC 2104 HMAC-SHA256, RFC 5869 HKDF-SHA256, and RFC 8439 ChaCha20-Poly1305 AEAD.
- `src/coding/erasure.c` — L1-tiled NEON XOR parity, split-nibble GF(2^8) multiply-add, and GF(2^8) inverse.
- `src/coding/reed_solomon.c` — systematic Cauchy GF(2^8) multi-erasure Reed-Solomon encoder and Gauss-Jordan decoder.
- `src/compression/lz_codec.c` — Shannon entropy compressibility probe, hash-table LZ77 block compressor, and bomb-safe bounded decompressor.
- `src/geo/haversine.c` — WGS-84 great-circle distance in meters and privacy-preserving regional grid quantization.
- `src/sync/bloom.c` — 64-bit double-hashed Bloom set-reconciliation filter.
- `src/sync/custody.c` — 64-bit compressed custody acknowledgment bitmap.
- `bench/bench_native.c` — reproducible native throughput benchmark harness.
- `bench/verify_native.c` — RFC cryptographic vector and functional verification suite.

## ABI and Safety Laws

- Every `.c` and `.h` file begins on line 1 with `/* SPDX-License-Identifier: Apache-2.0 */`, followed by `Copyright (C) 2026 Chris M. Perez Santiago`.
- Use pure ISO C / Linux `man7.org` block and inline comments (`/* ... */`) with plain-English technical prose (no `//`, no `/**` JSDoc tags, no Markdown backticks, no dashed banners).
- Compile with `clang -std=c11 -O3 -Wall -Wextra -Werror -fPIC -shared -Iinclude`.
- Export a stable integer ABI version via `pudn_accel_abi_version(void)`.
- Zero undefined behavior: explicit `size_t` / `uint32_t` / `uint64_t` bounds checking on every buffer length and index before dereferencing.
- Staging buffers are bounded by `PUDN_ACCEL_MAX_STAGE_BYTES` (16 MiB) with safe resize and overflow checks.
- Constant-time comparisons (`pudn_accel_ct_equal`) must never short-circuit on mismatch.
- The laboratory in `packages/lab` keeps the same comment style and adds one spacing rule: a variable definition, a loop, or a condition stands apart from its neighbours by an empty line. `test/spacing.py` adds what is missing when run without `--check`, and `--check` only reports it. See [[src/PudnLab]].

## Referenced by

- [[00-INDEX]]
- [[grammar/pudu]]
- [[seams/NativeAccel]]
- [[src/PudnLab]]
- [[decisions/ADR-0002-c11-native-accelerator]]
- [[handoffs/2026-12-31-javascript-ranking]]
- [[handoffs/2026-12-31-native-unreachable]]
