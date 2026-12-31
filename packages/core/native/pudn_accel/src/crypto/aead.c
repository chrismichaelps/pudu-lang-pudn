/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdlib.h>
#include <string.h>
#include "pudn_internal.h"

#define PUDN_SHA256_BLOCK_BYTES 64u
#define PUDN_SHA256_DIGEST_BYTES 32u
#define PUDN_AEAD_KEY_BYTES 32u
#define PUDN_AEAD_NONCE_BYTES 12u
#define PUDN_AEAD_TAG_BYTES 16u
#define PUDN_HKDF_MAX_OUT_BYTES 4096u

/* Scrub sensitive key material via volatile stores */
static void secure_zero(void *ptr, size_t len) {
  volatile uint8_t *p = (volatile uint8_t *)ptr;

  for (size_t i = 0; i < len; ++i) {
    p[i] = 0u;
  }
}

/* Little-endian word helpers */
static uint32_t load_le32(const uint8_t *p) {
  return ((uint32_t)p[0])
       | ((uint32_t)p[1] << 8u)
       | ((uint32_t)p[2] << 16u)
       | ((uint32_t)p[3] << 24u);
}

static void store_le32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8u) & 0xFFu);
  p[2] = (uint8_t)((v >> 16u) & 0xFFu);
  p[3] = (uint8_t)((v >> 24u) & 0xFFu);
}

static void store_le64(uint8_t *p, uint64_t v) {
  store_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
  store_le32(p + 4u, (uint32_t)(v >> 32u));
}

static uint32_t rotl32(uint32_t v, unsigned int c) {
  return (v << c) | (v >> (32u - c));
}

/* RFC 2104 HMAC-SHA256 core */
static int hmac_sha256_internal(
  const uint8_t *key,
  size_t key_len,
  const uint8_t *msg,
  size_t msg_len,
  uint8_t out[PUDN_SHA256_DIGEST_BYTES]
) {
  if (msg_len > PUDN_ACCEL_MAX_STAGE_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  uint8_t k_block[PUDN_SHA256_BLOCK_BYTES]; /* Normalized 64-byte HMAC key */

  memset(k_block, 0, sizeof(k_block));

  if (key_len > PUDN_SHA256_BLOCK_BYTES) {
    /* Hash keys longer than one SHA-256 block */
    pudn_sha256_compute(key, key_len, k_block);
  } else if (key_len > 0u) {
    memcpy(k_block, key, key_len);
  }

  uint8_t ipad[PUDN_SHA256_BLOCK_BYTES]; /* Inner pad (key XOR 0x36) */
  uint8_t opad[PUDN_SHA256_BLOCK_BYTES]; /* Outer pad (key XOR 0x5c) */

  for (size_t i = 0; i < PUDN_SHA256_BLOCK_BYTES; ++i) {
    ipad[i] = (uint8_t)(k_block[i] ^ 0x36u);
    opad[i] = (uint8_t)(k_block[i] ^ 0x5Cu);
  }

  size_t inner_len = PUDN_SHA256_BLOCK_BYTES + msg_len;
  uint8_t stack_buf[512];
  uint8_t *inner_buf = stack_buf;
  int heap_alloc = 0;

  if (inner_len > sizeof(stack_buf)) {
    inner_buf = (uint8_t *)malloc(inner_len);

    if (inner_buf == NULL) {
      secure_zero(k_block, sizeof(k_block));
      secure_zero(ipad, sizeof(ipad));
      secure_zero(opad, sizeof(opad));

      return PUDN_RC_ALLOC_FAILED;
    }

    heap_alloc = 1;
  }

  memcpy(inner_buf, ipad, PUDN_SHA256_BLOCK_BYTES);

  if (msg_len > 0u) {
    memcpy(inner_buf + PUDN_SHA256_BLOCK_BYTES, msg, msg_len);
  }

  uint8_t inner_hash[PUDN_SHA256_DIGEST_BYTES];

  pudn_sha256_compute(inner_buf, inner_len, inner_hash);

  uint8_t outer_buf[PUDN_SHA256_BLOCK_BYTES + PUDN_SHA256_DIGEST_BYTES];

  memcpy(outer_buf, opad, PUDN_SHA256_BLOCK_BYTES);
  memcpy(outer_buf + PUDN_SHA256_BLOCK_BYTES, inner_hash, PUDN_SHA256_DIGEST_BYTES);
  pudn_sha256_compute(outer_buf, sizeof(outer_buf), out);

  if (heap_alloc) {
    secure_zero(inner_buf, inner_len);
    free(inner_buf);
  } else {
    secure_zero(stack_buf, sizeof(stack_buf));
  }

  secure_zero(k_block, sizeof(k_block));
  secure_zero(ipad, sizeof(ipad));
  secure_zero(opad, sizeof(opad));
  secure_zero(inner_hash, sizeof(inner_hash));
  secure_zero(outer_buf, sizeof(outer_buf));

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_hmac_sha256 - compute RFC 2104 HMAC-SHA256
 *
 * SYNOPSIS
 *      int32_t pudn_accel_hmac_sha256(int32_t key_len, int32_t msg_len);
 *
 * DESCRIPTION
 *      Reads key from g_pudn_stage_a[0..key_len) and message from
 *      g_pudn_stage_b[0..msg_len), writes the 32-byte MAC to g_pudn_output,
 *      and scrubs intermediate key pads via volatile stores.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG /
 *      PUDN_RC_OVERFLOW / PUDN_RC_ALLOC_FAILED on error.
 */
int32_t pudn_accel_hmac_sha256(int32_t key_len, int32_t msg_len) {
  if (key_len < 0 || msg_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t klen = (size_t)key_len;
  size_t mlen = (size_t)msg_len;

  if ((klen > 0u && (g_pudn_stage_a == NULL || klen > g_pudn_stage_a_cap))
      || (mlen > 0u && (g_pudn_stage_b == NULL || mlen > g_pudn_stage_b_cap))) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, PUDN_SHA256_DIGEST_BYTES);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  int rc = hmac_sha256_internal(g_pudn_stage_a, klen, g_pudn_stage_b, mlen, out);

  if (rc != PUDN_RC_OK) {
    g_pudn_output_len = 0u;

    return rc;
  }

  g_pudn_output_len = PUDN_SHA256_DIGEST_BYTES;

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_hkdf_sha256 - derive keys with RFC 5869 HKDF-SHA256
 *
 * SYNOPSIS
 *      int32_t pudn_accel_hkdf_sha256(int32_t ikm_len, int32_t salt_len,
 *                                     int32_t info_len, int32_t out_len);
 *
 * DESCRIPTION
 *      Reads ikm || salt || info from g_pudn_stage_a, performs HKDF-Extract
 *      (using 32 zero bytes when salt_len == 0) and HKDF-Expand, writes
 *      out_len bytes (1..4096) to g_pudn_output, and wipes PRK state.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG /
 *      PUDN_RC_OVERFLOW / PUDN_RC_ALLOC_FAILED on error.
 */
int32_t pudn_accel_hkdf_sha256(int32_t ikm_len, int32_t salt_len, int32_t info_len, int32_t out_len) {
  if (ikm_len <= 0 || salt_len < 0 || info_len < 0
      || out_len <= 0 || (size_t)out_len > PUDN_HKDF_MAX_OUT_BYTES) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t total_check = (uint64_t)ikm_len + (uint64_t)salt_len + (uint64_t)info_len;

  if (total_check > (uint64_t)PUDN_ACCEL_MAX_STAGE_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t ilen = (size_t)ikm_len;
  size_t slen = (size_t)salt_len;
  size_t infolen = (size_t)info_len;
  size_t olen = (size_t)out_len;
  size_t total_in = ilen + slen + infolen;

  if (g_pudn_stage_a == NULL || total_in > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, olen);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  const uint8_t *ikm = g_pudn_stage_a;
  const uint8_t *salt = g_pudn_stage_a + ilen;
  const uint8_t *info = salt + slen;

  uint8_t zero_salt[PUDN_SHA256_DIGEST_BYTES];

  memset(zero_salt, 0, sizeof(zero_salt));

  uint8_t prk[PUDN_SHA256_DIGEST_BYTES];
  int rc = hmac_sha256_internal(
    slen > 0u ? salt : zero_salt,
    slen > 0u ? slen : PUDN_SHA256_DIGEST_BYTES,
    ikm,
    ilen,
    prk
  );

  if (rc != PUDN_RC_OK) {
    secure_zero(prk, sizeof(prk));
    g_pudn_output_len = 0u;

    return rc;
  }

  size_t t_buf_cap = PUDN_SHA256_DIGEST_BYTES + infolen + 1u;
  uint8_t *t_buf = (uint8_t *)malloc(t_buf_cap);

  if (t_buf == NULL) {
    secure_zero(prk, sizeof(prk));
    g_pudn_output_len = 0u;

    return PUDN_RC_ALLOC_FAILED;
  }

  uint8_t t_prev[PUDN_SHA256_DIGEST_BYTES];
  size_t produced = 0u;
  uint8_t counter = 1u;

  while (produced < olen) {
    size_t pos = 0u;

    if (counter > 1u) {
      memcpy(t_buf, t_prev, PUDN_SHA256_DIGEST_BYTES);
      pos = PUDN_SHA256_DIGEST_BYTES;
    }

    if (infolen > 0u) {
      memcpy(t_buf + pos, info, infolen);
      pos += infolen;
    }

    t_buf[pos++] = counter;

    rc = hmac_sha256_internal(prk, PUDN_SHA256_DIGEST_BYTES, t_buf, pos, t_prev);

    if (rc != PUDN_RC_OK) {
      secure_zero(t_buf, t_buf_cap);
      free(t_buf);
      secure_zero(prk, sizeof(prk));
      secure_zero(t_prev, sizeof(t_prev));
      g_pudn_output_len = 0u;

      return rc;
    }

    size_t take = olen - produced;

    if (take > PUDN_SHA256_DIGEST_BYTES) {
      take = PUDN_SHA256_DIGEST_BYTES;
    }

    memcpy(out + produced, t_prev, take);
    produced += take;
    counter++;
  }

  secure_zero(t_buf, t_buf_cap);
  free(t_buf);
  secure_zero(prk, sizeof(prk));
  secure_zero(t_prev, sizeof(t_prev));
  g_pudn_output_len = olen;

  return PUDN_RC_OK;
}

/* RFC 8439 ChaCha20 quarter-round and 64-byte block generator */
#define QR(a, b, c, d)                        \
  do {                                        \
    (a) += (b); (d) = rotl32((d) ^ (a), 16u); \
    (c) += (d); (b) = rotl32((b) ^ (c), 12u); \
    (a) += (b); (d) = rotl32((d) ^ (a), 8u);  \
    (c) += (d); (b) = rotl32((b) ^ (c), 7u);  \
  } while (0)

static void chacha20_block(
  const uint8_t key[32],
  uint32_t counter,
  const uint8_t nonce[12],
  uint8_t out[64]
) {
  uint32_t s[16];

  s[0] = 0x61707865u;
  s[1] = 0x3320646Eu;
  s[2] = 0x79622D32u;
  s[3] = 0x6B206574u;

  for (int i = 0; i < 8; ++i) {
    s[4 + i] = load_le32(key + (size_t)i * 4u);
  }

  s[12] = counter;
  s[13] = load_le32(nonce);
  s[14] = load_le32(nonce + 4u);
  s[15] = load_le32(nonce + 8u);

  uint32_t x[16];

  memcpy(x, s, sizeof(x));

  for (int r = 0; r < 10; ++r) {
    QR(x[0], x[4], x[8],  x[12]);
    QR(x[1], x[5], x[9],  x[13]);
    QR(x[2], x[6], x[10], x[14]);
    QR(x[3], x[7], x[11], x[15]);
    QR(x[0], x[5], x[10], x[15]);
    QR(x[1], x[6], x[11], x[12]);
    QR(x[2], x[7], x[8],  x[13]);
    QR(x[3], x[4], x[9],  x[14]);
  }

  for (int i = 0; i < 16; ++i) {
    store_le32(out + (size_t)i * 4u, x[i] + s[i]);
  }

  secure_zero(s, sizeof(s));
  secure_zero(x, sizeof(x));
}

/* XOR input with ChaCha20 keystream starting at initial_counter */
static void chacha20_xor(
  const uint8_t key[32],
  uint32_t initial_counter,
  const uint8_t nonce[12],
  const uint8_t *in,
  uint8_t *out,
  size_t len
) {
  uint8_t block[64];
  uint32_t ctr = initial_counter;
  size_t offset = 0u;

  while (offset < len) {
    chacha20_block(key, ctr++, nonce, block);

    size_t chunk = len - offset;

    if (chunk > 64u) {
      chunk = 64u;
    }

    for (size_t i = 0; i < chunk; ++i) {
      out[offset + i] = (uint8_t)(in[offset + i] ^ block[i]);
    }

    offset += chunk;
  }

  secure_zero(block, sizeof(block));
}

/* Constant-time 26-bit limb Poly1305 state (RFC 8439) */
typedef struct {
  uint32_t r[5];
  uint32_t h[5];
  uint32_t pad[4];
  uint8_t buf[16];
  size_t leftover;
} poly1305_ctx;

static void poly1305_init(poly1305_ctx *st, const uint8_t key[32]) {
  st->r[0] = (load_le32(key + 0u)) & 0x3FFFFFFu;
  st->r[1] = (load_le32(key + 3u) >> 2u) & 0x3FFFF03u;
  st->r[2] = (load_le32(key + 6u) >> 4u) & 0x3FFC0FFu;
  st->r[3] = (load_le32(key + 9u) >> 6u) & 0x3F03FFFu;
  st->r[4] = (load_le32(key + 12u) >> 8u) & 0x00FFFFFu;

  st->h[0] = st->h[1] = st->h[2] = st->h[3] = st->h[4] = 0u;

  st->pad[0] = load_le32(key + 16u);
  st->pad[1] = load_le32(key + 20u);
  st->pad[2] = load_le32(key + 24u);
  st->pad[3] = load_le32(key + 28u);
  st->leftover = 0u;
}

static void poly1305_block(poly1305_ctx *st, const uint8_t m[16], uint32_t hibit) {
  uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
  uint32_t s1 = r1 * 5u, s2 = r2 * 5u, s3 = r3 * 5u, s4 = r4 * 5u;
  uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

  h0 += (load_le32(m + 0u)) & 0x3FFFFFFu;
  h1 += (load_le32(m + 3u) >> 2u) & 0x3FFFFFFu;
  h2 += (load_le32(m + 6u) >> 4u) & 0x3FFFFFFu;
  h3 += (load_le32(m + 9u) >> 6u) & 0x3FFFFFFu;
  h4 += (load_le32(m + 12u) >> 8u) | hibit;

  uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
  uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
  uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
  uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
  uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

  uint32_t c;

  c = (uint32_t)(d0 >> 26u); h0 = (uint32_t)d0 & 0x3FFFFFFu;
  d1 += c; c = (uint32_t)(d1 >> 26u); h1 = (uint32_t)d1 & 0x3FFFFFFu;
  d2 += c; c = (uint32_t)(d2 >> 26u); h2 = (uint32_t)d2 & 0x3FFFFFFu;
  d3 += c; c = (uint32_t)(d3 >> 26u); h3 = (uint32_t)d3 & 0x3FFFFFFu;
  d4 += c; c = (uint32_t)(d4 >> 26u); h4 = (uint32_t)d4 & 0x3FFFFFFu;
  h0 += c * 5u; c = h0 >> 26u; h0 &= 0x3FFFFFFu;
  h1 += c;

  st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly1305_update(poly1305_ctx *st, const uint8_t *m, size_t bytes) {
  if (st->leftover > 0u) {
    size_t want = 16u - st->leftover;

    if (want > bytes) {
      want = bytes;
    }

    memcpy(st->buf + st->leftover, m, want);
    bytes -= want;
    m += want;
    st->leftover += want;

    if (st->leftover < 16u) {
      return;
    }

    poly1305_block(st, st->buf, 1u << 24u);
    st->leftover = 0u;
  }

  while (bytes >= 16u) {
    poly1305_block(st, m, 1u << 24u);
    m += 16u;
    bytes -= 16u;
  }

  if (bytes > 0u) {
    memcpy(st->buf, m, bytes);
    st->leftover = bytes;
  }
}

static void poly1305_pad16(poly1305_ctx *st, size_t len) {
  static const uint8_t zeros[16] = {0};
  size_t rem = len & 15u;

  if (rem != 0u) {
    poly1305_update(st, zeros, 16u - rem);
  }
}

static void poly1305_finish(poly1305_ctx *st, uint8_t mac[16]) {
  if (st->leftover > 0u) {
    st->buf[st->leftover++] = 1u;

    while (st->leftover < 16u) {
      st->buf[st->leftover++] = 0u;
    }

    poly1305_block(st, st->buf, 0u);
  }

  uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
  uint32_t c;

  c = h1 >> 26u; h1 &= 0x3FFFFFFu;
  h2 += c; c = h2 >> 26u; h2 &= 0x3FFFFFFu;
  h3 += c; c = h3 >> 26u; h3 &= 0x3FFFFFFu;
  h4 += c; c = h4 >> 26u; h4 &= 0x3FFFFFFu;
  h0 += c * 5u; c = h0 >> 26u; h0 &= 0x3FFFFFFu;
  h1 += c;

  uint32_t g0 = h0 + 5u; c = g0 >> 26u; g0 &= 0x3FFFFFFu;
  uint32_t g1 = h1 + c;  c = g1 >> 26u; g1 &= 0x3FFFFFFu;
  uint32_t g2 = h2 + c;  c = g2 >> 26u; g2 &= 0x3FFFFFFu;
  uint32_t g3 = h3 + c;  c = g3 >> 26u; g3 &= 0x3FFFFFFu;
  uint32_t g4 = h4 + c - (1u << 26u);

  uint32_t mask = (g4 >> 31u) - 1u;

  g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
  mask = ~mask;
  h0 = (h0 & mask) | g0;
  h1 = (h1 & mask) | g1;
  h2 = (h2 & mask) | g2;
  h3 = (h3 & mask) | g3;
  h4 = (h4 & mask) | g4;

  h0 = ((h0) | (h1 << 26u)) & 0xFFFFFFFFu;
  h1 = ((h1 >> 6u) | (h2 << 20u)) & 0xFFFFFFFFu;
  h2 = ((h2 >> 12u) | (h3 << 14u)) & 0xFFFFFFFFu;
  h3 = ((h3 >> 18u) | (h4 << 8u)) & 0xFFFFFFFFu;

  uint64_t f;

  f = (uint64_t)h0 + st->pad[0];                h0 = (uint32_t)f;
  f = (uint64_t)h1 + st->pad[1] + (f >> 32u);   h1 = (uint32_t)f;
  f = (uint64_t)h2 + st->pad[2] + (f >> 32u);   h2 = (uint32_t)f;
  f = (uint64_t)h3 + st->pad[3] + (f >> 32u);   h3 = (uint32_t)f;

  store_le32(mac + 0u, h0);
  store_le32(mac + 4u, h1);
  store_le32(mac + 8u, h2);
  store_le32(mac + 12u, h3);
  secure_zero(st, sizeof(*st));
}

/* Compute RFC 8439 Poly1305 AEAD tag over AAD, ciphertext, and lengths */
static void aead_compute_tag(
  const uint8_t key[32],
  const uint8_t nonce[12],
  const uint8_t *aad,
  size_t aad_len,
  const uint8_t *ct,
  size_t ct_len,
  uint8_t tag[16]
) {
  uint8_t poly_key[64]; /* One-time Poly1305 key from ChaCha20 block 0 */

  chacha20_block(key, 0u, nonce, poly_key);

  poly1305_ctx st;

  poly1305_init(&st, poly_key);

  if (aad_len > 0u) {
    /* Authenticate AAD with 16-byte zero padding */
    poly1305_update(&st, aad, aad_len);
    poly1305_pad16(&st, aad_len);
  }

  if (ct_len > 0u) {
    /* Authenticate ciphertext with 16-byte zero padding */
    poly1305_update(&st, ct, ct_len);
    poly1305_pad16(&st, ct_len);
  }

  uint8_t lens[16]; /* Little-endian 64-bit AAD and ciphertext lengths */

  store_le64(lens, (uint64_t)aad_len);
  store_le64(lens + 8u, (uint64_t)ct_len);
  poly1305_update(&st, lens, 16u);
  poly1305_finish(&st, tag);
  secure_zero(poly_key, sizeof(poly_key));
}

/*
 * NAME
 *      pudn_accel_aead_seal - encrypt and authenticate with ChaCha20-Poly1305
 *
 * SYNOPSIS
 *      int32_t pudn_accel_aead_seal(int32_t pt_len, int32_t aad_len);
 *
 * DESCRIPTION
 *      Reads key(32) || nonce(12) || aad(aad_len) from g_pudn_stage_a and
 *      plaintext(pt_len) from g_pudn_stage_b. Encrypts starting at ChaCha20
 *      counter 1, authenticates AAD and ciphertext with a one-time Poly1305
 *      key from counter 0, and writes ciphertext || tag(16) to g_pudn_output.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG /
 *      PUDN_RC_OVERFLOW / PUDN_RC_ALLOC_FAILED on error.
 */
int32_t pudn_accel_aead_seal(int32_t pt_len, int32_t aad_len) {
  if (pt_len < 0 || aad_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t plen = (size_t)pt_len;
  size_t alen = (size_t)aad_len;

  if (alen > PUDN_ACCEL_MAX_STAGE_BYTES - (PUDN_AEAD_KEY_BYTES + PUDN_AEAD_NONCE_BYTES)) {
    return PUDN_RC_OVERFLOW;
  }

  size_t header_len = PUDN_AEAD_KEY_BYTES + PUDN_AEAD_NONCE_BYTES + alen;

  if (g_pudn_stage_a == NULL || header_len > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  if (plen > 0u && (g_pudn_stage_b == NULL || plen > g_pudn_stage_b_cap)) {
    return PUDN_RC_INVALID_ARG;
  }

  if (plen > PUDN_ACCEL_MAX_STAGE_BYTES - PUDN_AEAD_TAG_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t out_total = plen + PUDN_AEAD_TAG_BYTES;
  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, out_total);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  const uint8_t *key = g_pudn_stage_a;
  const uint8_t *nonce = g_pudn_stage_a + PUDN_AEAD_KEY_BYTES;
  const uint8_t *aad = nonce + PUDN_AEAD_NONCE_BYTES;

  if (plen > 0u) {
    chacha20_xor(key, 1u, nonce, g_pudn_stage_b, out, plen);
  }

  aead_compute_tag(key, nonce, aad, alen, out, plen, out + plen);
  g_pudn_output_len = out_total;

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_aead_open - verify Poly1305 tag and decrypt ChaCha20 ciphertext
 *
 * SYNOPSIS
 *      int32_t pudn_accel_aead_open(int32_t ct_len, int32_t aad_len);
 *
 * DESCRIPTION
 *      Reads key(32) || nonce(12) || aad(aad_len) from g_pudn_stage_a and
 *      ciphertext(ct_len) || tag(16) from g_pudn_stage_b. Verifies the 16-byte
 *      Poly1305 tag in constant time before decrypting; on mismatch, resets
 *      g_pudn_output_len to 0 without writing plaintext.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on authentic payload, PUDN_RC_AUTH_FAILED on tag
 *      mismatch, or PUDN_RC_INVALID_ARG / PUDN_RC_OVERFLOW / PUDN_RC_ALLOC_FAILED.
 */
int32_t pudn_accel_aead_open(int32_t ct_len, int32_t aad_len) {
  if (ct_len < 0 || aad_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t clen = (size_t)ct_len;
  size_t alen = (size_t)aad_len;

  if (alen > PUDN_ACCEL_MAX_STAGE_BYTES - (PUDN_AEAD_KEY_BYTES + PUDN_AEAD_NONCE_BYTES)
      || clen > PUDN_ACCEL_MAX_STAGE_BYTES - PUDN_AEAD_TAG_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t header_len = PUDN_AEAD_KEY_BYTES + PUDN_AEAD_NONCE_BYTES + alen;

  if (g_pudn_stage_a == NULL || header_len > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  if (g_pudn_stage_b == NULL || clen + PUDN_AEAD_TAG_BYTES > g_pudn_stage_b_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  const uint8_t *key = g_pudn_stage_a;
  const uint8_t *nonce = g_pudn_stage_a + PUDN_AEAD_KEY_BYTES;
  const uint8_t *aad = nonce + PUDN_AEAD_NONCE_BYTES;
  const uint8_t *ct = g_pudn_stage_b;
  const uint8_t *tag = g_pudn_stage_b + clen;

  uint8_t expected_tag[PUDN_AEAD_TAG_BYTES];

  aead_compute_tag(key, nonce, aad, alen, ct, clen, expected_tag);

  /* Constant-time tag verification before decrypting */
  volatile uint8_t diff = 0u;

  for (size_t i = 0; i < PUDN_AEAD_TAG_BYTES; ++i) {
    diff = (uint8_t)(diff | (uint8_t)(expected_tag[i] ^ tag[i]));
  }

  secure_zero(expected_tag, sizeof(expected_tag));

  if (diff != 0u) {
    g_pudn_output_len = 0u;

    return PUDN_RC_AUTH_FAILED;
  }

  if (clen == 0u) {
    g_pudn_output_len = 0u;

    return PUDN_RC_OK;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, clen);

  if (out == NULL) {
    g_pudn_output_len = 0u;

    return PUDN_RC_ALLOC_FAILED;
  }

  chacha20_xor(key, 1u, nonce, ct, out, clen);
  g_pudn_output_len = clen;

  return PUDN_RC_OK;
}
