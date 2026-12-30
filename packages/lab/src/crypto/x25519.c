/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * X25519, after RFC 7748. A number is sixteen limbs of 16 bits.
 */
#include <string.h>

#include "digest.h"

typedef int64_t limbs[16];

static void carry(limbs x) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    int64_t over = x[i] >> 16;

    x[i] -= over * 65536;
    x[(i + 1u) % 16u] += i == 15u ? 38 * over : over;
  }
}

static void swap_if(limbs a, limbs b, int64_t yes) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    int64_t t = -yes & (a[i] ^ b[i]);

    a[i] ^= t;
    b[i] ^= t;
  }
}

static void add(limbs out, const limbs a, const limbs b) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out[i] = a[i] + b[i];
  }
}

static void subtract(limbs out, const limbs a, const limbs b) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out[i] = a[i] - b[i];
  }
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
    swap_if(t, m, 1 - below);
  }

  for (uint32_t i = 0u; i < 16u; ++i) {
    out[2u * i] = (uint8_t)(t[i] & 0xff);
    out[2u * i + 1u] = (uint8_t)(t[i] >> 8 & 0xff);
  }
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
  static const limbs FACTOR = { 0xdb41, 1 };
  uint8_t k[32];
  limbs x;
  limbs a = { 1 };
  limbs b;
  limbs c = { 0 };
  limbs d = { 1 };
  limbs e;
  limbs f;

  memcpy(k, scalar, 32u);
  k[31] = (uint8_t)((k[31] & 127u) | 64u);
  k[0] &= 248u;
  unpack(x, point);
  memcpy(b, x, sizeof(limbs));

  for (int i = 254; i >= 0; --i) {
    int64_t bit = k[i >> 3] >> (i & 7) & 1;

    swap_if(a, b, bit);
    swap_if(c, d, bit);
    add(e, a, c);
    subtract(a, a, c);
    add(c, b, d);
    subtract(b, b, d);
    multiply(d, e, e);
    multiply(f, a, a);
    multiply(a, c, a);
    multiply(c, b, e);
    add(e, a, c);
    subtract(a, a, c);
    multiply(b, a, a);
    subtract(c, d, f);
    multiply(a, c, FACTOR);
    add(a, a, d);
    multiply(c, c, a);
    multiply(a, d, f);
    multiply(d, b, x);
    multiply(b, e, e);
    swap_if(a, b, bit);
    swap_if(c, d, bit);
  }

  invert(c, c);
  multiply(a, a, c);
  pack(out, a);
}

void x25519_public(uint8_t out[32], const uint8_t scalar[32]) {
  static const uint8_t BASE[32] = { 9u };

  x25519(out, scalar, BASE);
}
