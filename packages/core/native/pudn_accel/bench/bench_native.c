/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Throughput benchmark harness for libpudn_accel.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "pudn_accel.h"

/* Monotonic timestamp in seconds */
static double now_sec(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(void) {
  const int32_t n = 4 * 1024 * 1024;
  const int iters = 16;

  printf(
    "pudn_accel ABI %d — modular C11 benchmark (cores=%d, tier=%d, flags=0x%x)\n",
    pudn_accel_abi_version(),
    pudn_accel_hw_cpu_cores(),
    pudn_accel_hw_recommended_tier(),
    pudn_accel_hw_flags()
  );

  uint8_t *a = (uint8_t *)(uintptr_t)pudn_accel_stage_a(n);
  uint8_t *b = (uint8_t *)(uintptr_t)pudn_accel_stage_b(n);

  for (int32_t i = 0; i < n; ++i) {
    a[i] = (uint8_t)((i * 31 + 17) & 0xFF);
    b[i] = (uint8_t)((i * 73 + 91) & 0xFF);
  }

  double t0 = now_sec();
  int chunks = 0;

  for (int it = 0; it < iters; ++it) {
    int32_t off = 0;

    while (off < n) {
      off += pudn_accel_fastcdc_cut(n, off, 16384, 65536, 262144);
      chunks++;
    }
  }

  printf("FastCDC Gear chunking    : %.1f MiB/s (%d chunks)\n", 64.0 / (now_sec() - t0), chunks);

  t0 = now_sec();

  for (int it = 0; it < iters; ++it) {
    pudn_accel_sha256_stage_a(n);
  }

  printf("FIPS 180-4 SHA-256       : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  t0 = now_sec();

  for (int it = 0; it < iters; ++it) {
    pudn_accel_xor_parity(n);
  }

  printf("NEON/64-bit XOR parity   : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  t0 = now_sec();

  for (int it = 0; it < iters; ++it) {
    pudn_accel_gf256_mul_add(n, 7);
  }

  printf("GF(2^8) mul-add coding   : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  t0 = now_sec();

  for (int it = 0; it < iters; ++it) {
    pudn_accel_rs_encode(4, 2, n / 4);
  }

  printf("Reed-Solomon (4,2) enc   : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  t0 = now_sec();

  for (int it = 0; it < iters; ++it) {
    pudn_accel_aead_seal(n - 16, 16);
  }

  printf("ChaCha20-Poly1305 AEAD   : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  for (int32_t i = 0; i < 262144; ++i) {
    a[i] = (uint8_t)("PUDN-TELEMETRY-FRAME-0123456789-"[i & 31]);
  }

  t0 = now_sec();

  for (int it = 0; it < 256; ++it) {
    pudn_accel_lz_compress(262144);
  }

  printf("LZ77 block compress      : %.1f MiB/s\n", 64.0 / (now_sec() - t0));

  for (int i = 0; i < 1024 * 64; ++i) {
    a[i] = (uint8_t)("0123456789abcdef"[i & 15]);
  }

  t0 = now_sec();

  for (int it = 0; it < 200; ++it) {
    pudn_accel_merkle_root_batch(1024);
  }

  printf("Merkle batch (1024 lvs)  : %.1f trees/s\n", 200.0 / (now_sec() - t0));

  pudn_accel_bloom_init(65536);
  t0 = now_sec();

  for (int it = 0; it < 100000; ++it) {
    a[0] = (uint8_t)(it & 0xFF);
    a[1] = (uint8_t)((it >> 8) & 0xFF);
    pudn_accel_bloom_insert_stage_a(32);
  }

  printf("Bloom insert (32B key)   : %.1f M ops/s\n", 0.1 / (now_sec() - t0));

  return 0;
}
