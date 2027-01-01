/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Ed25519 verification, after RFC 8032. A number is sixteen limbs of 16 bits.
 * The laboratory takes no care against timing.
 */
#include <string.h>

#include "digest.h"

typedef int64_t limbs[16];

typedef struct {
  limbs x;
  limbs y;
  limbs z;
  limbs t;
} point;

static const uint64_t ORDER[4] = { 0x5812631a5cf5d3edULL, 0x14def9dea2f79cd6ULL, 0x0000000000000000ULL, 0x1000000000000000ULL };

static void carry(limbs x) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    int64_t over = x[i] >> 16;

    x[i] -= over * 65536;
    x[(i + 1u) % 16u] += i == 15u ? 38 * over : over;
  }
}

static void add(limbs out, const limbs a, const limbs b) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out[i] = a[i] + b[i];
  }

  carry(out);
}

static void subtract(limbs out, const limbs a, const limbs b) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out[i] = a[i] - b[i];
  }

  carry(out);
}

static void multiply(limbs out, const limbs a, const limbs b) {
  int64_t t[31] = { 0 };

  for (uint32_t i = 0u; i < 16u; ++i) {
    for (uint32_t j = 0u; j < 16u; ++j) {
      t[i + j] += a[i] * b[j];
    }
  }

  for (uint32_t i = 0u; i < 15u; ++i) {
    t[i] += 38 * t[i + 16u];
  }

  memcpy(out, t, sizeof(limbs));
  carry(out);
  carry(out);
}

static void square(limbs out, const limbs in) { multiply(out, in, in); }

static void invert(limbs out, const limbs in) {
  limbs c;

  memcpy(c, in, sizeof(limbs));

  for (int i = 253; i >= 0; --i) {
    multiply(c, c, c);

    if (i != 2 && i != 4) {
      multiply(c, c, in);
    }
  }

  memcpy(out, c, sizeof(limbs));
}

static void unpack(limbs out, const uint8_t in[32]) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out[i] = in[2u * i] + ((int64_t)in[2u * i + 1u] << 8);
  }

  out[15] &= 0x7fff;
}

static void pack(uint8_t out[32], const limbs in) {
  limbs t;
  limbs m;

  memcpy(t, in, sizeof(limbs));
  carry(t);
  carry(t);
  carry(t);

  for (uint32_t round = 0u; round < 2u; ++round) {
    m[0] = t[0] - 0xffed;

    for (uint32_t i = 1u; i < 15u; ++i) {
      m[i] = t[i] - 0xffff - ((m[i - 1u] >> 16) & 1);
      m[i - 1u] &= 0xffff;
    }

    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);

    int64_t below = (m[15] >> 16) & 1;

    m[14] &= 0xffff;

    for (uint32_t i = 0u; i < 16u; ++i) {
      int64_t take = -(1 - below) & (t[i] ^ m[i]);

      t[i] ^= take;
    }
  }

  for (uint32_t i = 0u; i < 16u; ++i) {
    out[2u * i] = (uint8_t)(t[i] & 0xff);
    out[2u * i + 1u] = (uint8_t)(t[i] >> 8 & 0xff);
  }
}

static int same_limbs(const limbs a, const limbs b) {
  uint8_t left[32];
  uint8_t right[32];

  pack(left, a);
  pack(right, b);

  return memcmp(left, right, 32u) == 0;
}

static int is_zero(const limbs a) {
  uint8_t packed[32];

  pack(packed, a);

  for (uint32_t i = 0u; i < 32u; ++i) {
    if (packed[i] != 0u) {
      return 0;
    }
  }

  return 1;
}

static int is_odd(const limbs a) {
  uint8_t packed[32];

  pack(packed, a);

  return packed[0] & 1;
}

static void power(limbs out, const limbs in, const uint8_t exp[32]) {
  limbs r = { 1 };

  for (int i = 255; i >= 0; --i) {
    square(r, r);

    if ((exp[i >> 3] >> (i & 7) & 1) != 0) {
      multiply(r, r, in);
    }
  }

  memcpy(out, r, sizeof(limbs));
}

static int root(limbs out, const limbs square_of) {
  static const uint8_t RAISE[32] = { 0xfeu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu,
                                     0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0x0fu };
  static const uint8_t ROOT_OF_LESS_ONE[32] = { 0xb0u, 0xa0u, 0x0eu, 0x4au, 0x27u, 0x1bu, 0xeeu, 0xc4u, 0x78u, 0xe4u, 0x2fu, 0xadu, 0x06u, 0x18u, 0x43u, 0x2fu,
                                               0xa7u, 0xd7u, 0xfbu, 0x3du, 0x99u, 0x00u, 0x4du, 0x2bu, 0x0bu, 0xdfu, 0xc1u, 0x4fu, 0x80u, 0x24u, 0x83u, 0x2bu };
  limbs trial;
  limbs again;
  limbs factor;

  power(trial, square_of, RAISE);
  square(again, trial);

  if (!same_limbs(again, square_of)) {
    unpack(factor, ROOT_OF_LESS_ONE);
    multiply(trial, trial, factor);
    square(again, trial);

    if (!same_limbs(again, square_of)) {
      return 0;
    }
  }

  memcpy(out, trial, sizeof(limbs));

  return 1;
}

static void identity(point *p) {
  memset(p, 0, sizeof(*p));
  p->y[0] = 1;
  p->z[0] = 1;
}

static void twice_d(limbs out) {
  static const uint8_t D[32] = { 0xa3u, 0x78u, 0x59u, 0x13u, 0xcau, 0x4du, 0xebu, 0x75u, 0xabu, 0xd8u, 0x41u, 0x41u, 0x4du, 0x0au, 0x70u, 0x00u,
                                 0x98u, 0xe8u, 0x79u, 0x77u, 0x79u, 0x40u, 0xc7u, 0x8cu, 0x73u, 0xfeu, 0x6fu, 0x2bu, 0xeeu, 0x6cu, 0x03u, 0x52u };
  limbs d;

  unpack(d, D);
  add(out, d, d);
}

static void add_points(point *out, const point *a, const point *b) {
  limbs d2;
  limbs A;
  limbs B;
  limbs C;
  limbs D;
  limbs E;
  limbs F;
  limbs G;
  limbs H;
  limbs t;
  point r;

  twice_d(d2);
  subtract(t, a->y, a->x);
  subtract(A, b->y, b->x);
  multiply(A, t, A);
  add(t, a->y, a->x);
  add(B, b->y, b->x);
  multiply(B, t, B);
  multiply(C, a->t, b->t);
  multiply(C, C, d2);
  multiply(D, a->z, b->z);
  add(D, D, D);
  subtract(E, B, A);
  subtract(F, D, C);
  add(G, D, C);
  add(H, B, A);
  multiply(r.x, E, F);
  multiply(r.y, G, H);
  multiply(r.t, E, H);
  multiply(r.z, F, G);
  *out = r;
}

static void double_point(point *out, const point *a) { add_points(out, a, a); }

static int decode(point *out, const uint8_t in[32]) {
  static const uint8_t D[32] = { 0xa3u, 0x78u, 0x59u, 0x13u, 0xcau, 0x4du, 0xebu, 0x75u, 0xabu, 0xd8u, 0x41u, 0x41u, 0x4du, 0x0au, 0x70u, 0x00u,
                                 0x98u, 0xe8u, 0x79u, 0x77u, 0x79u, 0x40u, 0xc7u, 0x8cu, 0x73u, 0xfeu, 0x6fu, 0x2bu, 0xeeu, 0x6cu, 0x03u, 0x52u };
  limbs y;
  limbs y2;
  limbs u;
  limbs v;
  limbs d;
  limbs one = { 1 };
  limbs inv;
  limbs x2;
  uint8_t packed[32];
  uint8_t again[32];

  unpack(y, in);
  pack(packed, y);

  if (memcmp(packed, in, 31u) != 0 || (packed[31] & 0x7fu) != (in[31] & 0x7fu)) {
    return 0;
  }

  square(y2, y);
  subtract(u, y2, one);
  unpack(d, D);
  multiply(v, d, y2);
  add(v, v, one);
  invert(inv, v);
  multiply(x2, u, inv);

  if (is_zero(x2)) {
    if ((in[31] >> 7) != 0u) {
      return 0;
    }

    memset(out->x, 0, sizeof(out->x));
  } else if (!root(out->x, x2)) {
    return 0;
  } else if (is_odd(out->x) != (in[31] >> 7)) {
    subtract(out->x, (limbs){ 0 }, out->x);
  }

  memcpy(out->y, y, sizeof(y));
  memset(out->z, 0, sizeof(out->z));
  out->z[0] = 1;
  multiply(out->t, out->x, out->y);
  pack(again, out->y);

  return memcmp(again, packed, 32u) == 0;
}

static void encode(uint8_t out[32], const point *p) {
  limbs inv;
  limbs x;
  limbs y;

  invert(inv, p->z);
  multiply(x, p->x, inv);
  multiply(y, p->y, inv);
  pack(out, y);
  out[31] = (uint8_t)(out[31] | (is_odd(x) ? 0x80u : 0u));
}

static void times(point *out, const uint8_t scalar[32], const point *base) {
  point r;

  identity(&r);

  for (int i = 255; i >= 0; --i) {
    double_point(&r, &r);

    if ((scalar[i >> 3] >> (i & 7) & 1) != 0) {
      add_points(&r, &r, base);
    }
  }

  *out = r;
}

static void base_point(point *out) {
  static const uint8_t B[32] = { 0x58u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u,
                                 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u, 0x66u };

  (void)decode(out, B);
}

static uint64_t limb_at(const uint8_t *in, uint32_t i) {
  uint64_t value = 0u;

  for (uint32_t b = 0u; b < 8u; ++b) {
    value |= (uint64_t)in[8u * i + b] << (8u * b);
  }

  return value;
}

static int below_order(const uint8_t s[32]) {
  for (int i = 3; i >= 0; --i) {
    uint64_t got = limb_at(s, (uint32_t)i);

    if (got < ORDER[i]) {
      return 1;
    }

    if (got > ORDER[i]) {
      return 0;
    }
  }

  return 0;
}

static int at_least_shifted(const uint64_t n[9], unsigned shift) {
  uint64_t wide[9] = { 0u };
  unsigned words = shift / 64u;
  unsigned bits = shift % 64u;

  for (uint32_t i = 0u; i < 4u; ++i) {
    if (words + i < 9u) {
      wide[words + i] |= ORDER[i] << bits;
    }

    if (bits != 0u && words + i + 1u < 9u) {
      wide[words + i + 1u] |= ORDER[i] >> (64u - bits);
    }
  }

  for (int i = 8; i >= 0; --i) {
    if (n[i] > wide[i]) {
      return 1;
    }

    if (n[i] < wide[i]) {
      return 0;
    }
  }

  return 1;
}

static void take_shifted(uint64_t n[9], unsigned shift) {
  uint64_t wide[9] = { 0u };
  unsigned words = shift / 64u;
  unsigned bits = shift % 64u;
  uint64_t borrow = 0u;

  for (uint32_t i = 0u; i < 4u; ++i) {
    if (words + i < 9u) {
      wide[words + i] |= ORDER[i] << bits;
    }

    if (bits != 0u && words + i + 1u < 9u) {
      wide[words + i + 1u] |= ORDER[i] >> (64u - bits);
    }
  }

  for (uint32_t i = 0u; i < 9u; ++i) {
    uint64_t diff = n[i] - wide[i];
    uint64_t under = n[i] < wide[i] || diff < borrow;

    n[i] = diff - borrow;
    borrow = under;
  }
}

static void reduce(uint8_t out[32], const uint8_t in[64]) {
  uint64_t n[9] = { 0u };

  for (uint32_t i = 0u; i < 8u; ++i) {
    n[i] = limb_at(in, i);
  }

  for (int shift = 259; shift >= 0; --shift) {
    if (at_least_shifted(n, (unsigned)shift)) {
      take_shifted(n, (unsigned)shift);
    }
  }

  for (uint32_t i = 0u; i < 4u; ++i) {
    for (uint32_t b = 0u; b < 8u; ++b) {
      out[8u * i + b] = (uint8_t)(n[i] >> (8u * b));
    }
  }
}

int ed25519_verify(const uint8_t signature[64], const void *message, size_t len, const uint8_t key[32]) {
  point R;
  point A;
  point left;
  point right;
  point hashed;
  point base;
  uint8_t digest[64];
  uint8_t reduced[32];
  uint8_t packed_left[32];
  uint8_t packed_right[32];
  sha512 s;

  if (!below_order(signature + 32) || !decode(&R, signature) || !decode(&A, key)) {
    return -1;
  }

  sha512_begin(&s);
  sha512_add(&s, signature, 32u);
  sha512_add(&s, key, 32u);

  if (len > 0u) {
    sha512_add(&s, message, len);
  }

  sha512_end(&s, digest);
  reduce(reduced, digest);
  base_point(&base);
  times(&left, signature + 32, &base);
  times(&hashed, reduced, &A);
  add_points(&right, &R, &hashed);
  encode(packed_left, &left);
  encode(packed_right, &right);

  return memcmp(packed_left, packed_right, 32u) == 0 ? 0 : -1;
}
