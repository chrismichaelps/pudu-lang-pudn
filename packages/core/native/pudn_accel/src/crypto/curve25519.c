/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "pudn_internal.h"

typedef int64_t gf[16];

static const uint8_t X25519_BASEPOINT[32] = { 9u };

static const gf GF_ZERO = { 0 };
static const gf GF_ONE = { 1 };
static const gf GF_D = {
  0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
  0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203
};
static const gf GF_D2 = {
  0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
  0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406
};
static const gf GF_X = {
  0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
  0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169
};
static const gf GF_Y = {
  0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
  0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666
};
static const gf GF_I = {
  0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
  0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83
};
static const gf GF_121665 = { 0xdb41, 1 };

static const uint64_t SHA512_K[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
  0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
  0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
  0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
  0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
  0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
  0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
  0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
  0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
  0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
  0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
  0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
  0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
  0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static const uint8_t ED_L[32] = {
  0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
  0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
};

static void curve_secure_wipe(void *ptr, size_t len) {
  volatile uint8_t *p = (volatile uint8_t *)ptr;

  while (len-- > 0u) {
    *p++ = 0u;
  }
}

static uint64_t ror64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static uint64_t load64_be(const uint8_t *p) {
  return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) |
         ((uint64_t)p[3] << 32) | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
         ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

static void store64_be(uint8_t *p, uint64_t v) {
  p[0] = (uint8_t)(v >> 56);
  p[1] = (uint8_t)(v >> 48);
  p[2] = (uint8_t)(v >> 40);
  p[3] = (uint8_t)(v >> 32);
  p[4] = (uint8_t)(v >> 24);
  p[5] = (uint8_t)(v >> 16);
  p[6] = (uint8_t)(v >> 8);
  p[7] = (uint8_t)v;
}

typedef struct {
  uint64_t h[8];
  uint8_t buf[128];
  size_t buf_len;
  uint64_t total_len;
} sha512_ctx;

static void sha512_compress(sha512_ctx *ctx, const uint8_t block[128]) {
  uint64_t w[80];

  for (int i = 0; i < 16; ++i) {
    w[i] = load64_be(block + i * 8);
  }

  for (int i = 16; i < 80; ++i) {
    uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);

    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  uint64_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
  uint64_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], hh = ctx->h[7];

  for (int i = 0; i < 80; ++i) {
    uint64_t S1 = ror64(e, 14) ^ ror64(e, 18) ^ ror64(e, 41);
    uint64_t ch = (e & f) ^ ((~e) & g);
    uint64_t t1 = hh + S1 + ch + SHA512_K[i] + w[i];
    uint64_t S0 = ror64(a, 28) ^ ror64(a, 34) ^ ror64(a, 39);
    uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint64_t t2 = S0 + maj;

    hh = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }

  ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
  ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += hh;
}

static void sha512_init(sha512_ctx *ctx) {
  ctx->h[0] = 0x6a09e667f3bcc908ULL; ctx->h[1] = 0xbb67ae8584caa73bULL;
  ctx->h[2] = 0x3c6ef372fe94f82bULL; ctx->h[3] = 0xa54ff53a5f1d36f1ULL;
  ctx->h[4] = 0x510e527fade682d1ULL; ctx->h[5] = 0x9b05688c2b3e6c1fULL;
  ctx->h[6] = 0x1f83d9abfb41bd6bULL; ctx->h[7] = 0x5be0cd19137e2179ULL;
  ctx->buf_len = 0u;
  ctx->total_len = 0u;
}

static void sha512_update(sha512_ctx *ctx, const uint8_t *data, size_t len) {
  ctx->total_len += (uint64_t)len;

  while (len > 0u) {
    size_t take = 128u - ctx->buf_len;

    if (take > len) {
      take = len;
    }

    memcpy(ctx->buf + ctx->buf_len, data, take);
    ctx->buf_len += take;
    data += take;
    len -= take;

    if (ctx->buf_len == 128u) {
      sha512_compress(ctx, ctx->buf);
      ctx->buf_len = 0u;
    }
  }
}

static void sha512_final(sha512_ctx *ctx, uint8_t out[64]) {
  uint64_t bits_lo = ctx->total_len << 3;
  uint64_t bits_hi = ctx->total_len >> 61;

  ctx->buf[ctx->buf_len++] = 0x80u;

  if (ctx->buf_len > 112u) {
    memset(ctx->buf + ctx->buf_len, 0, 128u - ctx->buf_len);
    sha512_compress(ctx, ctx->buf);
    ctx->buf_len = 0u;
  }

  memset(ctx->buf + ctx->buf_len, 0, 112u - ctx->buf_len);
  store64_be(ctx->buf + 112, bits_hi);
  store64_be(ctx->buf + 120, bits_lo);
  sha512_compress(ctx, ctx->buf);

  for (int i = 0; i < 8; ++i) {
    store64_be(out + i * 8, ctx->h[i]);
  }
}

static void gf_set(gf o, const gf a) {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i];
  }
}

static void gf_car(gf o) {
  for (int i = 0; i < 16; ++i) {
    o[i] += (1LL << 16);

    int64_t c = o[i] >> 16;

    o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
    o[i] -= c * 65536LL;
  }
}

static void gf_sel(gf p, gf q, int b) {
  int64_t c = ~(int64_t)(b - 1);

  for (int i = 0; i < 16; ++i) {
    int64_t t = c & (p[i] ^ q[i]);

    p[i] ^= t;
    q[i] ^= t;
  }
}

static void gf_pack(uint8_t o[32], const gf n) {
  gf m, t;

  gf_set(t, n);
  gf_car(t);
  gf_car(t);
  gf_car(t);

  for (int j = 0; j < 2; ++j) {
    m[0] = t[0] - 0xffed;

    for (int i = 1; i < 15; ++i) {
      m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
      m[i - 1] &= 0xffff;
    }

    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);

    int b = (int)((m[15] >> 16) & 1);

    m[14] &= 0xffff;
    gf_sel(t, m, 1 - b);
  }

  for (int i = 0; i < 16; ++i) {
    o[2 * i] = (uint8_t)(t[i] & 0xff);
    o[2 * i + 1] = (uint8_t)(t[i] >> 8);
  }
}

static void gf_unpack(gf o, const uint8_t n[32]) {
  for (int i = 0; i < 16; ++i) {
    o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
  }

  o[15] &= 0x7fff;
}

static void gf_add(gf o, const gf a, const gf b) {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i] + b[i];
  }
}

static void gf_sub(gf o, const gf a, const gf b) {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i] - b[i];
  }
}

static void gf_mul(gf o, const gf a, const gf b) {
  int64_t t[31];

  for (int i = 0; i < 31; ++i) {
    t[i] = 0;
  }

  for (int i = 0; i < 16; ++i) {
    for (int j = 0; j < 16; ++j) {
      t[i + j] += a[i] * b[j];
    }
  }

  for (int i = 0; i < 15; ++i) {
    t[i] += 38 * t[i + 16];
  }

  for (int i = 0; i < 16; ++i) {
    o[i] = t[i];
  }

  gf_car(o);
  gf_car(o);
}

static void gf_sqr(gf o, const gf a) {
  gf_mul(o, a, a);
}

static void gf_inv(gf o, const gf i) {
  gf c;

  gf_set(c, i);

  for (int a = 253; a >= 0; --a) {
    gf_sqr(c, c);

    if (a != 2 && a != 4) {
      gf_mul(c, c, i);
    }
  }

  gf_set(o, c);
}

static void gf_pow2523(gf o, const gf i) {
  gf c;

  gf_set(c, i);

  for (int a = 250; a >= 0; --a) {
    gf_sqr(c, c);

    if (a != 1) {
      gf_mul(c, c, i);
    }
  }

  gf_set(o, c);
}

static int gf_neq(const gf a, const gf b) {
  uint8_t c[32], d[32];

  gf_pack(c, a);
  gf_pack(d, b);

  uint8_t diff = 0u;

  for (int i = 0; i < 32; ++i) {
    diff |= (uint8_t)(c[i] ^ d[i]);
  }

  return diff != 0u;
}

static uint8_t gf_parity(const gf a) {
  uint8_t d[32];

  gf_pack(d, a);

  return d[0] & 1u;
}

/*
 * NAME
 *      pudn_accel_x25519_raw - RFC 7748 constant-time X25519 scalar multiply
 *
 * SYNOPSIS
 *      int32_t pudn_accel_x25519_raw(uint8_t out_shared[32],
 *                                    const uint8_t scalar[32],
 *                                    const uint8_t point[32]);
 *
 * DESCRIPTION
 *      Performs clamped constant-time Montgomery-ladder scalar multiplication
 *      over Curve25519 (GF(2^255 - 19)) per RFC 7748.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG on NULL pointers.
 */
int32_t pudn_accel_x25519_raw(
  uint8_t out_shared[32],
  const uint8_t scalar[32],
  const uint8_t point[32]
) {
  if (out_shared == NULL || scalar == NULL || point == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t z[32];

  memcpy(z, scalar, 32u);
  z[0] &= 248u;
  z[31] = (uint8_t)((z[31] & 127u) | 64u);

  gf x, a, b, c, d, e, f;

  gf_unpack(x, point);
  gf_set(a, GF_ONE);
  gf_set(b, x);
  gf_set(c, GF_ZERO);
  gf_set(d, GF_ONE);

  for (int i = 254; i >= 0; --i) {
    int r = (z[i >> 3] >> (i & 7)) & 1;

    gf_sel(a, b, r);
    gf_sel(c, d, r);
    gf_add(e, a, c);
    gf_sub(a, a, c);
    gf_add(c, b, d);
    gf_sub(b, b, d);
    gf_sqr(d, e);
    gf_sqr(f, a);
    gf_mul(a, c, a);
    gf_mul(c, b, e);
    gf_add(e, a, c);
    gf_sub(a, a, c);
    gf_sqr(b, a);
    gf_sub(c, d, f);
    gf_mul(a, c, GF_121665);
    gf_add(a, a, d);
    gf_mul(c, c, a);
    gf_mul(a, d, f);
    gf_mul(d, b, x);
    gf_sqr(b, e);
    gf_sel(a, b, r);
    gf_sel(c, d, r);
  }

  gf_inv(c, c);
  gf_mul(a, a, c);
  gf_pack(out_shared, a);
  curve_secure_wipe(z, sizeof(z));

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_x25519_base_raw - derive an X25519 public key from a scalar
 *
 * SYNOPSIS
 *      int32_t pudn_accel_x25519_base_raw(uint8_t out_pub[32],
 *                                         const uint8_t scalar[32]);
 *
 * DESCRIPTION
 *      Multiplies the RFC 7748 Curve25519 base point (u = 9) by scalar.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG on NULL pointers.
 */
int32_t pudn_accel_x25519_base_raw(uint8_t out_pub[32], const uint8_t scalar[32]) {
  return pudn_accel_x25519_raw(out_pub, scalar, X25519_BASEPOINT);
}

static void ed_add(gf p[4], gf q[4]) {
  gf a, b, c, d, t, e, f, g, h;

  gf_sub(a, p[1], p[0]);
  gf_sub(t, q[1], q[0]);
  gf_mul(a, a, t);
  gf_add(b, p[0], p[1]);
  gf_add(t, q[0], q[1]);
  gf_mul(b, b, t);
  gf_mul(c, p[3], q[3]);
  gf_mul(c, c, GF_D2);
  gf_mul(d, p[2], q[2]);
  gf_add(d, d, d);
  gf_sub(e, b, a);
  gf_sub(f, d, c);
  gf_add(g, d, c);
  gf_add(h, b, a);
  gf_mul(p[0], e, f);
  gf_mul(p[1], h, g);
  gf_mul(p[2], g, f);
  gf_mul(p[3], e, h);
}

static void ed_cswap(gf p[4], gf q[4], int b) {
  for (int i = 0; i < 4; ++i) {
    gf_sel(p[i], q[i], b);
  }
}

static void ed_scalarmult(gf p[4], gf q[4], const uint8_t s[32]) {
  gf_set(p[0], GF_ZERO);
  gf_set(p[1], GF_ONE);
  gf_set(p[2], GF_ONE);
  gf_set(p[3], GF_ZERO);

  for (int i = 255; i >= 0; --i) {
    int b = (s[i / 8] >> (i & 7)) & 1;

    ed_cswap(p, q, b);
    ed_add(q, p);
    ed_add(p, p);
    ed_cswap(p, q, b);
  }
}

static void ed_scalarbase(gf p[4], const uint8_t s[32]) {
  gf q[4];

  gf_set(q[0], GF_X);
  gf_set(q[1], GF_Y);
  gf_set(q[2], GF_ONE);
  gf_mul(q[3], GF_X, GF_Y);
  ed_scalarmult(p, q, s);
}

static void ed_pack_point(uint8_t r[32], gf p[4]) {
  gf tx, ty, zi;

  gf_inv(zi, p[2]);
  gf_mul(tx, p[0], zi);
  gf_mul(ty, p[1], zi);
  gf_pack(r, ty);
  r[31] ^= (uint8_t)(gf_parity(tx) << 7);
}

static int ed_unpack_neg(gf r[4], const uint8_t p[32]) {
  gf t, chk, num, den, den2, den4, den6;

  gf_set(r[2], GF_ONE);
  gf_unpack(r[1], p);
  gf_sqr(num, r[1]);
  gf_mul(den, num, GF_D);
  gf_sub(num, num, r[2]);
  gf_add(den, r[2], den);
  gf_sqr(den2, den);
  gf_sqr(den4, den2);
  gf_mul(den6, den4, den2);
  gf_mul(t, den6, num);
  gf_mul(t, t, den);
  gf_pow2523(t, t);
  gf_mul(t, t, num);
  gf_mul(t, t, den);
  gf_mul(t, t, den);
  gf_mul(r[0], t, den);

  gf_sqr(chk, r[0]);
  gf_mul(chk, chk, den);

  if (gf_neq(chk, num)) {
    gf_mul(r[0], r[0], GF_I);
  }

  gf_sqr(chk, r[0]);
  gf_mul(chk, chk, den);

  if (gf_neq(chk, num)) {
    return -1;
  }

  if (gf_parity(r[0]) == (p[31] >> 7)) {
    gf_sub(r[0], GF_ZERO, r[0]);
  }

  gf_mul(r[3], r[0], r[1]);

  return 0;
}

static void ed_mod_l(uint8_t r[32], int64_t x[64]) {
  for (int i = 63; i >= 32; --i) {
    int64_t carry = 0;

    for (int j = i - 32; j < i - 12; ++j) {
      x[j] += carry - 16 * x[i] * (int64_t)ED_L[j - (i - 32)];
      carry = (x[j] + 128) >> 8;
      x[j] -= carry * 256LL;
    }

    x[i - 12] += carry;
    x[i] = 0;
  }

  int64_t carry = 0;

  for (int j = 0; j < 32; ++j) {
    x[j] += carry - (x[31] >> 4) * (int64_t)ED_L[j];
    carry = x[j] >> 8;
    x[j] &= 255;
  }

  for (int j = 0; j < 32; ++j) {
    x[j] -= carry * (int64_t)ED_L[j];
  }

  for (int i = 0; i < 32; ++i) {
    x[i + 1] += x[i] >> 8;
    r[i] = (uint8_t)(x[i] & 255);
  }
}

static void ed_reduce(uint8_t r[64]) {
  int64_t x[64];

  for (int i = 0; i < 64; ++i) {
    x[i] = (int64_t)r[i];
  }

  for (int i = 0; i < 64; ++i) {
    r[i] = 0u;
  }

  ed_mod_l(r, x);
}

/*
 * NAME
 *      pudn_accel_ed25519_pubkey_raw - derive an RFC 8032 Ed25519 public key
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_pubkey_raw(uint8_t out_pub[32],
 *                                            const uint8_t seed[32]);
 *
 * DESCRIPTION
 *      Hashes seed with SHA-512, clamps the lower 32 bytes per RFC 8032, and
 *      computes the compressed twisted-Edwards public key point in out_pub.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG on NULL pointers.
 */
int32_t pudn_accel_ed25519_pubkey_raw(uint8_t out_pub[32], const uint8_t seed[32]) {
  if (out_pub == NULL || seed == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t d[64];
  sha512_ctx sh;

  sha512_init(&sh);
  sha512_update(&sh, seed, 32u);
  sha512_final(&sh, d);
  d[0] &= 248u;
  d[31] = (uint8_t)((d[31] & 127u) | 64u);

  gf p[4];

  ed_scalarbase(p, d);
  ed_pack_point(out_pub, p);
  curve_secure_wipe(d, sizeof(d));

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_ed25519_sign_raw - sign a message using RFC 8032 Ed25519
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_sign_raw(uint8_t out_sig[64],
 *                                          const uint8_t *msg, size_t msg_len,
 *                                          const uint8_t seed[32]);
 *
 * DESCRIPTION
 *      Produces a deterministic 64-byte RFC 8032 Ed25519 signature (R || S)
 *      over msg using the 32-byte private seed.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG on invalid inputs.
 */
int32_t pudn_accel_ed25519_sign_raw(
  uint8_t out_sig[64],
  const uint8_t *msg,
  size_t msg_len,
  const uint8_t seed[32]
) {
  if (out_sig == NULL || seed == NULL || (msg == NULL && msg_len > 0u)) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t d[64];
  sha512_ctx sh;

  sha512_init(&sh);
  sha512_update(&sh, seed, 32u);
  sha512_final(&sh, d);
  d[0] &= 248u;
  d[31] = (uint8_t)((d[31] & 127u) | 64u);

  gf p[4];
  uint8_t pub[32];

  ed_scalarbase(p, d);
  ed_pack_point(pub, p);

  uint8_t r[64];

  sha512_init(&sh);
  sha512_update(&sh, d + 32, 32u);

  if (msg_len > 0u) {
    sha512_update(&sh, msg, msg_len);
  }

  sha512_final(&sh, r);
  ed_reduce(r);

  ed_scalarbase(p, r);
  ed_pack_point(out_sig, p);

  uint8_t hram[64];

  sha512_init(&sh);
  sha512_update(&sh, out_sig, 32u);
  sha512_update(&sh, pub, 32u);

  if (msg_len > 0u) {
    sha512_update(&sh, msg, msg_len);
  }

  sha512_final(&sh, hram);
  ed_reduce(hram);

  int64_t x[64];

  for (int i = 0; i < 64; ++i) {
    x[i] = 0;
  }

  for (int i = 0; i < 32; ++i) {
    x[i] = (int64_t)r[i];
  }

  for (int i = 0; i < 32; ++i) {
    for (int j = 0; j < 32; ++j) {
      x[i + j] += (int64_t)hram[i] * (int64_t)d[j];
    }
  }

  ed_mod_l(out_sig + 32, x);
  curve_secure_wipe(d, sizeof(d));
  curve_secure_wipe(r, sizeof(r));
  curve_secure_wipe(x, sizeof(x));

  return PUDN_RC_OK;
}

/* Whether S is written in the one way it may be: below the group order, lowest byte first */
static int ed_is_below_order(const uint8_t s[32]) {
  for (int i = 31; i >= 0; --i) {
    if (s[i] != ED_L[i]) {
      return s[i] < ED_L[i];
    }
  }

  return 0;
}

/*
 * NAME
 *      pudn_accel_ed25519_verify_raw - verify an RFC 8032 Ed25519 signature
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_verify_raw(const uint8_t sig[64],
 *                                            const uint8_t *msg, size_t msg_len,
 *                                            const uint8_t pub[32]);
 *
 * DESCRIPTION
 *      Checks canonical S < L and verifies [S]B = R + [k]A on the twisted
 *      Edwards curve Ed25519 per RFC 8032.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK if valid, PUDN_RC_AUTH_FAILED if invalid, or
 *      PUDN_RC_INVALID_ARG on NULL pointers.
 */
int32_t pudn_accel_ed25519_verify_raw(
  const uint8_t sig[64],
  const uint8_t *msg,
  size_t msg_len,
  const uint8_t pub[32]
) {
  if (sig == NULL || pub == NULL || (msg == NULL && msg_len > 0u)) {
    return PUDN_RC_INVALID_ARG;
  }

  /* Otherwise anybody could turn a valid signature into another one */
  if (!ed_is_below_order(sig + 32)) {
    return PUDN_RC_AUTH_FAILED;
  }

  gf p[4], q[4];

  if (ed_unpack_neg(q, pub) != 0) {
    return PUDN_RC_AUTH_FAILED;
  }

  uint8_t h[64];
  sha512_ctx sh;

  sha512_init(&sh);
  sha512_update(&sh, sig, 32u);
  sha512_update(&sh, pub, 32u);

  if (msg_len > 0u) {
    sha512_update(&sh, msg, msg_len);
  }

  sha512_final(&sh, h);
  ed_reduce(h);

  ed_scalarmult(p, q, h);
  ed_scalarbase(q, sig + 32);
  ed_add(p, q);

  uint8_t t[32];

  ed_pack_point(t, p);

  uint8_t diff = 0u;

  for (int i = 0; i < 32; ++i) {
    diff |= (uint8_t)(t[i] ^ sig[i]);
  }

  return diff == 0u ? PUDN_RC_OK : PUDN_RC_AUTH_FAILED;
}

/*
 * NAME
 *      pudn_accel_x25519 - staged FFI wrapper for RFC 7748 X25519
 *
 * SYNOPSIS
 *      int32_t pudn_accel_x25519(void);
 *
 * DESCRIPTION
 *      Reads 32-byte scalar from stage A and 32-byte peer public key from
 *      stage B, writing the 32-byte shared secret to the output buffer.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or an error code on failure.
 */
int32_t pudn_accel_x25519(void) {
  if (g_pudn_stage_a_cap < 32u || g_pudn_stage_b_cap < 32u ||
      pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 32u) == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  int32_t rc = pudn_accel_x25519_raw(g_pudn_output, g_pudn_stage_a, g_pudn_stage_b);

  g_pudn_output_len = (rc == PUDN_RC_OK) ? 32u : 0u;

  return rc;
}

/*
 * NAME
 *      pudn_accel_x25519_base - staged FFI wrapper for X25519 public key
 *
 * SYNOPSIS
 *      int32_t pudn_accel_x25519_base(void);
 *
 * DESCRIPTION
 *      Reads 32-byte scalar from stage A and writes the 32-byte public key
 *      to the output buffer.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or an error code on failure.
 */
int32_t pudn_accel_x25519_base(void) {
  if (g_pudn_stage_a_cap < 32u ||
      pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 32u) == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  int32_t rc = pudn_accel_x25519_base_raw(g_pudn_output, g_pudn_stage_a);

  g_pudn_output_len = (rc == PUDN_RC_OK) ? 32u : 0u;

  return rc;
}

/*
 * NAME
 *      pudn_accel_ed25519_pubkey - staged FFI wrapper for Ed25519 public key
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_pubkey(void);
 *
 * DESCRIPTION
 *      Reads 32-byte private seed from stage A and writes the 32-byte Ed25519
 *      public key to the output buffer.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or an error code on failure.
 */
int32_t pudn_accel_ed25519_pubkey(void) {
  if (g_pudn_stage_a_cap < 32u ||
      pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 32u) == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  int32_t rc = pudn_accel_ed25519_pubkey_raw(g_pudn_output, g_pudn_stage_a);

  g_pudn_output_len = (rc == PUDN_RC_OK) ? 32u : 0u;

  return rc;
}

/*
 * NAME
 *      pudn_accel_ed25519_sign - staged FFI wrapper for Ed25519 signing
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_sign(int32_t msg_len);
 *
 * DESCRIPTION
 *      Reads msg_len message bytes from stage A and 32-byte private seed from
 *      stage B, writing the 64-byte Ed25519 signature to the output buffer.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or an error code on failure.
 */
int32_t pudn_accel_ed25519_sign(int32_t msg_len) {
  if (msg_len < 0 || (size_t)msg_len > g_pudn_stage_a_cap || g_pudn_stage_b_cap < 32u ||
      pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, 64u) == NULL) {
    return PUDN_RC_INVALID_ARG;
  }

  int32_t rc = pudn_accel_ed25519_sign_raw(g_pudn_output, g_pudn_stage_a, (size_t)msg_len, g_pudn_stage_b);

  g_pudn_output_len = (rc == PUDN_RC_OK) ? 64u : 0u;

  return rc;
}

/*
 * NAME
 *      pudn_accel_ed25519_verify - staged FFI wrapper for Ed25519 verification
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ed25519_verify(int32_t msg_len);
 *
 * DESCRIPTION
 *      Reads msg_len message bytes from stage A, 32-byte public key from
 *      stage B [0..32), and 64-byte signature from stage B [32..96).
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK when valid, PUDN_RC_AUTH_FAILED when invalid.
 */
int32_t pudn_accel_ed25519_verify(int32_t msg_len) {
  if (msg_len < 0 || (size_t)msg_len > g_pudn_stage_a_cap || g_pudn_stage_b_cap < 96u) {
    return PUDN_RC_INVALID_ARG;
  }

  g_pudn_output_len = 0u;

  return pudn_accel_ed25519_verify_raw(g_pudn_stage_b + 32, g_pudn_stage_a, (size_t)msg_len, g_pudn_stage_b);
}
