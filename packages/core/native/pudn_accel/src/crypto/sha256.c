/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdlib.h>
#include <string.h>
#include "pudn_internal.h"

#if defined(__ARM_FEATURE_CRYPTO) && defined(__aarch64__)
#include <arm_neon.h>
#define PUDN_HAS_ARM_SHA256 1
#else
#define PUDN_HAS_ARM_SHA256 0
#endif

/* Standard FIPS 180-4 SHA-256 round constants */
static const uint32_t SHA256_K[64] = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
  0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
  0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
  0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
  0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
  0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
  0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
  0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#if PUDN_HAS_ARM_SHA256

/* Load 16 bytes as four big-endian 32-bit lanes */
static inline uint32x4_t load_be32x4(const uint8_t *p) {
  return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p)));
}

/* ARMv8 hardware SHA-256 compression for one 64-byte block */
static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
  uint32x4_t abcd = vld1q_u32(state);
  uint32x4_t efgh = vld1q_u32(state + 4);
  uint32x4_t abcd_orig = abcd;
  uint32x4_t efgh_orig = efgh;

  uint32x4_t m0 = load_be32x4(block);
  uint32x4_t m1 = load_be32x4(block + 16);
  uint32x4_t m2 = load_be32x4(block + 32);
  uint32x4_t m3 = load_be32x4(block + 48);

  uint32x4_t t, tmp;

#define SHA256_4ROUNDS(M, K_IDX)                                \
  do {                                                          \
    t = vaddq_u32((M), vld1q_u32(SHA256_K + (K_IDX)));          \
    tmp = abcd;                                                 \
    abcd = vsha256hq_u32(abcd, efgh, t);                        \
    efgh = vsha256h2q_u32(efgh, tmp, t);                        \
  } while (0)

#define SHA256_SCHEDULE(M0, M1, M2, M3)                              \
  do {                                                               \
    (M0) = vsha256su1q_u32(vsha256su0q_u32((M0), (M1)), (M2), (M3)); \
  } while (0)

  SHA256_4ROUNDS(m0, 0);
  SHA256_4ROUNDS(m1, 4);
  SHA256_4ROUNDS(m2, 8);
  SHA256_4ROUNDS(m3, 12);

  SHA256_SCHEDULE(m0, m1, m2, m3); SHA256_4ROUNDS(m0, 16);
  SHA256_SCHEDULE(m1, m2, m3, m0); SHA256_4ROUNDS(m1, 20);
  SHA256_SCHEDULE(m2, m3, m0, m1); SHA256_4ROUNDS(m2, 24);
  SHA256_SCHEDULE(m3, m0, m1, m2); SHA256_4ROUNDS(m3, 28);

  SHA256_SCHEDULE(m0, m1, m2, m3); SHA256_4ROUNDS(m0, 32);
  SHA256_SCHEDULE(m1, m2, m3, m0); SHA256_4ROUNDS(m1, 36);
  SHA256_SCHEDULE(m2, m3, m0, m1); SHA256_4ROUNDS(m2, 40);
  SHA256_SCHEDULE(m3, m0, m1, m2); SHA256_4ROUNDS(m3, 44);

  SHA256_SCHEDULE(m0, m1, m2, m3); SHA256_4ROUNDS(m0, 48);
  SHA256_SCHEDULE(m1, m2, m3, m0); SHA256_4ROUNDS(m1, 52);
  SHA256_SCHEDULE(m2, m3, m0, m1); SHA256_4ROUNDS(m2, 56);
  SHA256_SCHEDULE(m3, m0, m1, m2); SHA256_4ROUNDS(m3, 60);

#undef SHA256_4ROUNDS
#undef SHA256_SCHEDULE

  vst1q_u32(state, vaddq_u32(abcd, abcd_orig));
  vst1q_u32(state + 4, vaddq_u32(efgh, efgh_orig));
}

#else

/* Portable 32-bit right rotation */
static inline uint32_t rotr32(uint32_t x, uint32_t n) {
  return (x >> n) | (x << (32u - n));
}

/* Portable ISO C11 SHA-256 compression for one 64-byte block */
static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
  uint32_t w[64];

  for (int i = 0; i < 16; ++i) {
    w[i] = ((uint32_t)block[i * 4] << 24)
         | ((uint32_t)block[i * 4 + 1] << 16)
         | ((uint32_t)block[i * 4 + 2] << 8)
         | ((uint32_t)block[i * 4 + 3]);
  }

  for (int i = 16; i < 64; ++i) {
    uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);

    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

  for (int i = 0; i < 64; ++i) {
    uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
    uint32_t ch = (e & f) ^ ((~e) & g);
    uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
    uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = s0 + maj;

    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }

  state[0] += a; state[1] += b; state[2] += c; state[3] += d;
  state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

#endif

/*
 * NAME
 *      pudn_sha256_compute - compute FIPS 180-4 SHA-256 over a byte span
 *
 * SYNOPSIS
 *      void pudn_sha256_compute(const uint8_t *data, size_t len, uint8_t out[32]);
 *
 * DESCRIPTION
 *      Compresses full 64-byte blocks with ARMv8 SHA-256 instructions when
 *      available (or scalar C11 fallback otherwise), applies Merkle-Damgard
 *      padding with 64-bit big-endian bit length, and writes 32 digest bytes
 *      into out. Safe when len == 0.
 */
void pudn_sha256_compute(const uint8_t *data, size_t len, uint8_t out[32]) {
  uint32_t state[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };

  /* Full 64-byte block compression */
  size_t pos = 0;

  while (pos + 64u <= len) {
    sha256_transform(state, data + pos);
    pos += 64u;
  }

  /* Merkle-Damgard 1-bit terminator and 64-bit length tail */
  uint8_t tail[128];

  memset(tail, 0, sizeof(tail));

  size_t rem = len - pos;

  if (rem > 0u) {
    memcpy(tail, data + pos, rem);
  }

  tail[rem] = 0x80u;

  size_t pad_len = (rem < 56u) ? 64u : 128u;
  uint64_t bit_len = (uint64_t)len * 8ULL;

  for (int i = 0; i < 8; ++i) {
    tail[pad_len - 1u - (size_t)i] = (uint8_t)(bit_len >> (i * 8));
  }

  sha256_transform(state, tail);

  if (pad_len == 128u) {
    sha256_transform(state, tail + 64u);
  }

  for (int i = 0; i < 8; ++i) {
    out[i * 4] = (uint8_t)(state[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(state[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(state[i] >> 8);
    out[i * 4 + 3] = (uint8_t)(state[i]);
  }
}

/*
 * NAME
 *      pudn_accel_sha256_stage_a - hash staged bytes with FIPS 180-4 SHA-256
 *
 * SYNOPSIS
 *      int32_t pudn_accel_sha256_stage_a(int32_t byte_len);
 *
 * DESCRIPTION
 *      Hashes g_pudn_stage_a[0..byte_len) (supporting byte_len == 0) and
 *      writes the 32-byte digest into g_pudn_output.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on invalid length,
 *      or PUDN_RC_ALLOC_FAILED on memory allocation failure.
 */
int32_t pudn_accel_sha256_stage_a(int32_t byte_len) {
  if (byte_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t n = (size_t)byte_len;

  if (n > 0u && (g_pudn_stage_a == NULL || n > g_pudn_stage_a_cap)) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 32u);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  static const uint8_t empty_sentinel = 0;

  pudn_sha256_compute(n > 0u ? g_pudn_stage_a : &empty_sentinel, n, out);
  g_pudn_output_len = 32u;

  return PUDN_RC_OK;
}

/* Format 32-byte digest into 64 lowercase ASCII hex characters */
/*
 * NAME
 *      pudn_accel_sha256_raw - reentrant SHA-256 over caller memory
 *
 * SYNOPSIS
 *      int32_t pudn_accel_sha256_raw(uint8_t out[32], const uint8_t *data,
 *                                    size_t len);
 *
 * DESCRIPTION
 *      Touches no staging arena, so threads may hash concurrently.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK, or PUDN_RC_INVALID_ARG on NULL input.
 */
int32_t pudn_accel_sha256_raw(uint8_t out[32], const uint8_t *data, size_t len) {
  static const uint8_t EMPTY[1] = {0u};

  if (out == NULL || (data == NULL && len > 0u)) {
    return PUDN_RC_INVALID_ARG;
  }

  pudn_sha256_compute(data != NULL ? data : EMPTY, len, out);

  return PUDN_RC_OK;
}

static void write_state(const uint32_t state[8], uint8_t out[32]) {
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = (uint8_t)(state[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(state[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(state[i] >> 8);
    out[i * 4 + 3] = (uint8_t)(state[i]);
  }
}

/* Begin a hash with one block of the secret, so each round costs two blocks and not four */
static void begin_keyed(uint32_t state[8], const uint8_t *secret, size_t len, uint8_t pad) {
  static const uint32_t FIRST[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };
  uint8_t block[64];

  for (size_t i = 0; i < sizeof(block); ++i) {
    block[i] = (uint8_t)((i < len ? secret[i] : 0u) ^ pad);
  }

  memcpy(state, FIRST, sizeof(FIRST));
  sha256_transform(state, block);
}

/* The last block of a hash that began with one block of the secret */
static void end_keyed(const uint32_t begun[8], const uint8_t *text, size_t len, uint8_t out[32]) {
  uint32_t state[8];
  uint8_t block[64] = {0u};
  size_t bits = (64u + len) * 8u;

  memcpy(block, text, len);
  block[len] = 0x80u;
  block[62] = (uint8_t)(bits >> 8);
  block[63] = (uint8_t)bits;
  memcpy(state, begun, sizeof(state));
  sha256_transform(state, block);
  write_state(state, out);
}

/*
 * NAME
 *      pudn_accel_stretch_sha256 - make a short secret expensive to guess
 *
 * SYNOPSIS
 *      int32_t pudn_accel_stretch_sha256(uint8_t out[32],
 *                                        const uint8_t *secret, size_t secret_len,
 *                                        const uint8_t *salt, size_t salt_len,
 *                                        uint32_t rounds);
 *
 * DESCRIPTION
 *      The first 32 bytes of PBKDF2 with HMAC-SHA-256 (RFC 8018). Touches no
 *      staging arena, so threads may use it at once. The secret may have up to
 *      64 bytes and the salt up to 48.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK, or PUDN_RC_INVALID_ARG on bad lengths.
 */
int32_t pudn_accel_stretch_sha256(uint8_t out[32], const uint8_t *secret, size_t secret_len, const uint8_t *salt, size_t salt_len, uint32_t rounds) {
  uint32_t inner[8];
  uint32_t outer[8];
  uint8_t turn[52] = {0u};

  if (out == NULL || secret == NULL || (salt == NULL && salt_len > 0u) || secret_len > 64u || salt_len > 48u || rounds == 0u) {
    return PUDN_RC_INVALID_ARG;
  }

  begin_keyed(inner, secret, secret_len, 0x36u);
  begin_keyed(outer, secret, secret_len, 0x5cu);

  if (salt_len > 0u) {
    memcpy(turn, salt, salt_len);
  }

  turn[salt_len + 3u] = 1u;
  end_keyed(inner, turn, salt_len + 4u, turn);
  end_keyed(outer, turn, 32u, turn);
  memcpy(out, turn, 32u);

  for (uint32_t i = 1u; i < rounds; ++i) {
    end_keyed(inner, turn, 32u, turn);
    end_keyed(outer, turn, 32u, turn);

    for (int k = 0; k < 32; ++k) {
      out[k] ^= turn[k];
    }
  }

  return PUDN_RC_OK;
}

static void to_lower_hex32(const uint8_t digest[32], uint8_t hex64[64]) {
  static const char HEX[17] = "0123456789abcdef";

  for (int i = 0; i < 32; ++i) {
    hex64[i * 2] = (uint8_t)HEX[(digest[i] >> 4) & 0x0Fu];
    hex64[i * 2 + 1] = (uint8_t)HEX[digest[i] & 0x0Fu];
  }
}

/*
 * NAME
 *      pudn_accel_merkle_root_batch - compute domain-separated Merkle root
 *
 * SYNOPSIS
 *      int32_t pudn_accel_merkle_root_batch(int32_t leaf_count);
 *
 * DESCRIPTION
 *      Reads leaf_count concatenated 64-byte lowercase hex block digests from
 *      g_pudn_stage_a, hashes leaves with 0x00 || "PUDN-LEAF-V1|" and pairs
 *      with 0x01 || "PUDN-NODE-V1|" (promoting trailing odd nodes unchanged),
 *      and writes the 32-byte root into g_pudn_output. For leaf_count == 0,
 *      computes SHA256("PUDN-EMPTY-V1").
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on bad bounds,
 *      or PUDN_RC_ALLOC_FAILED on memory exhaustion.
 */
int32_t pudn_accel_merkle_root_batch(int32_t leaf_count) {
  if (leaf_count < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 32u);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  if (leaf_count == 0) {
    static const uint8_t EMPTY_TAG[] = "PUDN-EMPTY-V1";

    pudn_sha256_compute(EMPTY_TAG, sizeof(EMPTY_TAG) - 1u, out);
    g_pudn_output_len = 32u;

    return PUDN_RC_OK;
  }

  size_t count = (size_t)leaf_count;

  if (count > (PUDN_ACCEL_MAX_STAGE_BYTES / 64u)
      || g_pudn_stage_a == NULL
      || count * 64u > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *level = (uint8_t *)malloc(count * 64u);

  if (level == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  uint8_t leaf_buf[78];

  leaf_buf[0] = 0x00u;
  memcpy(leaf_buf + 1, "PUDN-LEAF-V1|", 13u);

  uint8_t digest[32];

  for (size_t i = 0; i < count; ++i) {
    memcpy(leaf_buf + 14, g_pudn_stage_a + i * 64u, 64u);
    pudn_sha256_compute(leaf_buf, 78u, digest);
    to_lower_hex32(digest, level + i * 64u);
  }

  uint8_t node_buf[143];

  node_buf[0] = 0x01u;
  memcpy(node_buf + 1, "PUDN-NODE-V1|", 13u);
  node_buf[78] = (uint8_t)'|';

  size_t cur = count;

  while (cur > 1u) {
    size_t next = 0;

    for (size_t i = 0; i < cur; i += 2u) {
      if (i + 1u < cur) {
        /* Hash left and right sibling pair */
        memcpy(node_buf + 14, level + i * 64u, 64u);
        memcpy(node_buf + 79, level + (i + 1u) * 64u, 64u);
        pudn_sha256_compute(node_buf, 143u, digest);
        to_lower_hex32(digest, level + next * 64u);
      } else {
        /* Promote trailing odd node unchanged */
        memmove(level + next * 64u, level + i * 64u, 64u);
      }

      next++;
    }

    cur = next;
  }

  for (int i = 0; i < 32; ++i) {
    uint8_t hi = level[i * 2];
    uint8_t lo = level[i * 2 + 1];
    uint8_t h = (hi >= 'a') ? (uint8_t)(hi - 'a' + 10u) : (uint8_t)(hi - '0');
    uint8_t l = (lo >= 'a') ? (uint8_t)(lo - 'a' + 10u) : (uint8_t)(lo - '0');

    out[i] = (uint8_t)((h << 4) | l);
  }

  free(level);
  g_pudn_output_len = 32u;

  return PUDN_RC_OK;
}
