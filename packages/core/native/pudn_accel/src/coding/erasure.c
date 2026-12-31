/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <string.h>
#include "pudn_internal.h"

#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#define PUDN_HAS_NEON 1
#else
#define PUDN_HAS_NEON 0
#endif

static uint8_t g_gf256_mul[256][256];
static uint8_t g_gf256_inv[256];
static int g_gf256_ready = 0;

/* Russian-peasant multiplication over GF(2^8) mod 0x11D */
static uint8_t gf256_mul_slow(uint8_t a, uint8_t b) {
  uint8_t p = 0;

  for (int i = 0; i < 8; ++i) {
    if (b & 1u) {
      p ^= a;
    }

    uint8_t hi = (uint8_t)(a & 0x80u);

    a <<= 1u;

    if (hi) {
      a ^= 0x1Du;
    }

    b >>= 1u;
  }

  return p;
}

/* Populate GF(2^8) multiplication and inverse lookup tables */
static void init_gf256_tables(void) {
  if (g_gf256_ready) {
    return;
  }

  for (uint32_t a = 0; a < 256u; ++a) {
    g_gf256_inv[a] = 0;

    for (uint32_t b = 0; b < 256u; ++b) {
      uint8_t prod = gf256_mul_slow((uint8_t)a, (uint8_t)b);

      g_gf256_mul[a][b] = prod;

      if (prod == 1u) {
        g_gf256_inv[a] = (uint8_t)b;
      }
    }
  }

  g_gf256_ready = 1;
}

/*
 * NAME
 *      pudn_accel_xor_parity - L1-tiled NEON/64-bit XOR parity over two arenas
 *
 * SYNOPSIS
 *      int32_t pudn_accel_xor_parity(int32_t byte_len);
 *
 * DESCRIPTION
 *      Computes g_pudn_output[i] = g_pudn_stage_a[i] ^ g_pudn_stage_b[i]
 *      across byte_len bytes in 32 KiB L1 tiles using 64-byte unrolled NEON
 *      on ARM64 or alignment-safe 64-bit word XOR on scalar hosts.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on bad bounds,
 *      or PUDN_RC_ALLOC_FAILED on memory exhaustion.
 */
int32_t pudn_accel_xor_parity(int32_t byte_len) {
  if (byte_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  if (byte_len == 0) {
    g_pudn_output_len = 0;

    return PUDN_RC_OK;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || g_pudn_stage_b == NULL
      || n > g_pudn_stage_a_cap || n > g_pudn_stage_b_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, n);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  size_t tile_start = 0;

  while (tile_start < n) {
    size_t tile_end = tile_start + PUDN_ACCEL_L1_TILE_BYTES;

    if (tile_end > n) {
      tile_end = n;
    }

    size_t offset = tile_start;
#if PUDN_HAS_NEON
    while (offset + 64u <= tile_end) {
      __builtin_prefetch(g_pudn_stage_a + offset + 256u, 0, 1);
      __builtin_prefetch(g_pudn_stage_b + offset + 256u, 0, 1);

      uint8x16_t a0 = vld1q_u8(g_pudn_stage_a + offset);
      uint8x16_t a1 = vld1q_u8(g_pudn_stage_a + offset + 16u);
      uint8x16_t a2 = vld1q_u8(g_pudn_stage_a + offset + 32u);
      uint8x16_t a3 = vld1q_u8(g_pudn_stage_a + offset + 48u);
      uint8x16_t b0 = vld1q_u8(g_pudn_stage_b + offset);
      uint8x16_t b1 = vld1q_u8(g_pudn_stage_b + offset + 16u);
      uint8x16_t b2 = vld1q_u8(g_pudn_stage_b + offset + 32u);
      uint8x16_t b3 = vld1q_u8(g_pudn_stage_b + offset + 48u);

      vst1q_u8(out + offset, veorq_u8(a0, b0));
      vst1q_u8(out + offset + 16u, veorq_u8(a1, b1));
      vst1q_u8(out + offset + 32u, veorq_u8(a2, b2));
      vst1q_u8(out + offset + 48u, veorq_u8(a3, b3));
      offset += 64u;
    }
#else
    while (offset + sizeof(uint64_t) <= tile_end) {
      uint64_t va = 0;
      uint64_t vb = 0;

      memcpy(&va, g_pudn_stage_a + offset, sizeof(uint64_t));
      memcpy(&vb, g_pudn_stage_b + offset, sizeof(uint64_t));

      uint64_t vr = va ^ vb;

      memcpy(out + offset, &vr, sizeof(uint64_t));
      offset += sizeof(uint64_t);
    }
#endif
    for (; offset < tile_end; ++offset) {
      out[offset] = (uint8_t)(g_pudn_stage_a[offset] ^ g_pudn_stage_b[offset]);
    }

    tile_start = tile_end;
  }

  g_pudn_output_len = n;

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_gf256_mul_add - GF(2^8) linear multiply-accumulate
 *
 * SYNOPSIS
 *      int32_t pudn_accel_gf256_mul_add(int32_t byte_len, int32_t coeff);
 *
 * DESCRIPTION
 *      Computes g_pudn_output[i] = g_pudn_stage_a[i] ^ GF_MUL(g_pudn_stage_b[i], coeff)
 *      in GF(2^8) modulo 0x11D using split-nibble NEON vqtbl1q_u8 lookups on
 *      ARM64 or lookup tables on scalar CPUs.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on bad coeff or
 *      bounds, or PUDN_RC_ALLOC_FAILED on OOM.
 */
int32_t pudn_accel_gf256_mul_add(int32_t byte_len, int32_t coeff) {
  init_gf256_tables();

  if (byte_len < 0 || coeff < 0 || coeff > 255) {
    return PUDN_RC_INVALID_ARG;
  }

  if (byte_len == 0) {
    g_pudn_output_len = 0;

    return PUDN_RC_OK;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || g_pudn_stage_b == NULL
      || n > g_pudn_stage_a_cap || n > g_pudn_stage_b_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, n);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  memcpy(out, g_pudn_stage_a, n);
  pudn_gf256_mul_add_buf(out, g_pudn_stage_b, n, (uint8_t)coeff);
  g_pudn_output_len = n;

  return PUDN_RC_OK;
}

/* Internal GF(2^8) helpers shared with reed_solomon.c */
void pudn_gf256_init(void) {
  init_gf256_tables();
}

uint8_t pudn_gf256_mul_byte(uint8_t a, uint8_t b) {
  init_gf256_tables();

  return g_gf256_mul[a][b];
}

uint8_t pudn_gf256_inv_byte(uint8_t a) {
  init_gf256_tables();

  return g_gf256_inv[a];
}

void pudn_gf256_mul_add_buf(uint8_t *dst, const uint8_t *src, size_t len, uint8_t coeff) {
  init_gf256_tables();

  if (len == 0 || coeff == 0u) {
    return;
  }

  const uint8_t *row = g_gf256_mul[coeff];
#if PUDN_HAS_NEON
  uint8_t lo_arr[16];
  uint8_t hi_arr[16];

  for (uint32_t k = 0; k < 16u; ++k) {
    lo_arr[k] = row[k];
    hi_arr[k] = row[k << 4u];
  }

  uint8x16_t tbl_lo = vld1q_u8(lo_arr);
  uint8x16_t tbl_hi = vld1q_u8(hi_arr);
  uint8x16_t mask_lo = vdupq_n_u8(0x0Fu);
#endif
  size_t tile_start = 0;

  while (tile_start < len) {
    size_t tile_end = tile_start + PUDN_ACCEL_L1_TILE_BYTES;

    if (tile_end > len) {
      tile_end = len;
    }

    size_t offset = tile_start;
#if PUDN_HAS_NEON
    while (offset + 32u <= tile_end) {
      __builtin_prefetch(dst + offset + 256u, 1, 1);
      __builtin_prefetch(src + offset + 256u, 0, 1);

      uint8x16_t a0 = vld1q_u8(dst + offset);
      uint8x16_t b0 = vld1q_u8(src + offset);
      uint8x16_t p0 = veorq_u8(vqtbl1q_u8(tbl_lo, vandq_u8(b0, mask_lo)),
                               vqtbl1q_u8(tbl_hi, vshrq_n_u8(b0, 4)));

      vst1q_u8(dst + offset, veorq_u8(a0, p0));

      uint8x16_t a1 = vld1q_u8(dst + offset + 16u);
      uint8x16_t b1 = vld1q_u8(src + offset + 16u);
      uint8x16_t p1 = veorq_u8(vqtbl1q_u8(tbl_lo, vandq_u8(b1, mask_lo)),
                               vqtbl1q_u8(tbl_hi, vshrq_n_u8(b1, 4)));

      vst1q_u8(dst + offset + 16u, veorq_u8(a1, p1));
      offset += 32u;
    }
#endif
    for (; offset < tile_end; ++offset) {
      dst[offset] = (uint8_t)(dst[offset] ^ row[src[offset]]);
    }

    tile_start = tile_end;
  }
}

/*
 * NAME
 *      pudn_accel_gf256_inv - multiplicative inverse in GF(2^8) mod 0x11D
 *
 * SYNOPSIS
 *      int32_t pudn_accel_gf256_inv(int32_t value);
 *
 * DESCRIPTION
 *      Returns the unique non-zero element inv such that GF_MUL(value, inv) == 1.
 *
 * RETURN VALUE
 *      Returns the inverse in [1, 255], or PUDN_RC_INVALID_ARG if value is
 *      0 or outside [1, 255].
 */
int32_t pudn_accel_gf256_inv(int32_t value) {
  init_gf256_tables();

  if (value <= 0 || value > 255) {
    return PUDN_RC_INVALID_ARG;
  }

  return (int32_t)g_gf256_inv[(uint8_t)value];
}
