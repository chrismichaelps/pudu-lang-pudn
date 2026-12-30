/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * ChaCha20-Poly1305, after RFC 8439.
 */
#include <string.h>

#include "digest.h"

static uint32_t load(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void store(uint8_t *p, uint32_t v) {
  for (uint32_t i = 0u; i < 4u; ++i) {
    p[i] = (uint8_t)(v >> (8u * i));
  }
}

static uint32_t turn(uint32_t x, unsigned by) { return x << by | x >> (32u - by); }

static void quarter(uint32_t *w, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  w[a] += w[b]; w[d] = turn(w[d] ^ w[a], 16u);
  w[c] += w[d]; w[b] = turn(w[b] ^ w[c], 12u);
  w[a] += w[b]; w[d] = turn(w[d] ^ w[a], 8u);
  w[c] += w[d]; w[b] = turn(w[b] ^ w[c], 7u);
}

static void stream_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
  uint32_t s[16] = { 0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u };
  uint32_t w[16];

  for (uint32_t i = 0u; i < 8u; ++i) {
    s[4u + i] = load(key + 4u * i);
  }

  s[12] = counter;

  for (uint32_t i = 0u; i < 3u; ++i) {
    s[13u + i] = load(nonce + 4u * i);
  }

  memcpy(w, s, sizeof(w));

  for (uint32_t i = 0u; i < 10u; ++i) {
    for (uint32_t j = 0u; j < 4u; ++j) {
      quarter(w, j, 4u + j, 8u + j, 12u + j);
    }

    for (uint32_t j = 0u; j < 4u; ++j) {
      quarter(w, j, 4u + (j + 1u) % 4u, 8u + (j + 2u) % 4u, 12u + (j + 3u) % 4u);
    }
  }

  for (uint32_t i = 0u; i < 16u; ++i) {
    store(out + 4u * i, w[i] + s[i]);
  }
}

static void crypt(const uint8_t key[32], const uint8_t nonce[12], uint8_t *data, size_t len) {
  uint8_t pad[64];

  for (uint32_t counter = 1u; len > 0u; ++counter) {
    size_t take = len < 64u ? len : 64u;

    stream_block(key, counter, nonce, pad);

    for (size_t i = 0u; i < take; ++i) {
      data[i] ^= pad[i];
    }

    data += take;
    len -= take;
  }
}

/* A number modulo 2^130 - 5 in five limbs of 26 bits */
typedef struct { uint32_t r[5]; uint32_t h[5]; } poly;

static void poly_block(poly *p, const uint8_t in[16]) {
  uint64_t d[5];
  uint32_t t[4] = { load(in), load(in + 4), load(in + 8), load(in + 12) };

  p->h[0] += t[0] & 0x3ffffffu;
  p->h[1] += (t[0] >> 26 | t[1] << 6) & 0x3ffffffu;
  p->h[2] += (t[1] >> 20 | t[2] << 12) & 0x3ffffffu;
  p->h[3] += (t[2] >> 14 | t[3] << 18) & 0x3ffffffu;
  p->h[4] += t[3] >> 8 | 1u << 24;

  for (uint32_t i = 0u; i < 5u; ++i) {
    d[i] = 0u;

    for (uint32_t j = 0u; j < 5u; ++j) {
      d[i] += (uint64_t)p->h[j] * (j <= i ? p->r[i - j] : 5u * p->r[5u + i - j]);
    }
  }

  uint64_t over = 0u;

  for (uint32_t i = 0u; i < 5u; ++i) {
    d[i] += over;
    over = d[i] >> 26;
    p->h[i] = (uint32_t)d[i] & 0x3ffffffu;
  }

  p->h[0] += (uint32_t)(over * 5u);
  p->h[1] += p->h[0] >> 26;
  p->h[0] &= 0x3ffffffu;
}

static void poly_add(poly *p, const uint8_t *data, size_t len) {
  for (; len > 0u; data += 16) {
    uint8_t block[16] = { 0u };
    size_t take = len < 16u ? len : 16u;

    memcpy(block, data, take);
    poly_block(p, block);
    len -= take;

    if (take < 16u) {
      break;
    }
  }
}

static void tag_of(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len, const uint8_t *data, size_t len, uint8_t tag[16]) {
  uint8_t once[64];
  uint8_t lengths[16] = { 0u };
  uint32_t g[5];
  poly p = { { 0u }, { 0u } };

  stream_block(key, 0u, nonce, once);
  p.r[0] = load(once) & 0x3ffffffu;
  p.r[1] = load(once + 3) >> 2 & 0x3ffff03u;
  p.r[2] = load(once + 6) >> 4 & 0x3ffc0ffu;
  p.r[3] = load(once + 9) >> 6 & 0x3f03fffu;
  p.r[4] = load(once + 12) >> 8 & 0x00fffffu;
  poly_add(&p, aad, aad_len);
  poly_add(&p, data, len);
  store(lengths, (uint32_t)aad_len);
  store(lengths + 8, (uint32_t)len);
  store(lengths + 12, (uint32_t)((uint64_t)len >> 32));
  poly_add(&p, lengths, sizeof(lengths));

  for (uint32_t round = 0u; round < 2u; ++round) {
    uint32_t over = 0u;

    for (uint32_t i = 0u; i < 5u; ++i) {
      p.h[i] += over;
      over = p.h[i] >> 26;
      p.h[i] &= 0x3ffffffu;
    }

    p.h[0] += over * 5u;
  }

  /* The value less the modulus, taken when it is not negative */
  uint32_t over = 5u;

  for (uint32_t i = 0u; i < 5u; ++i) {
    g[i] = p.h[i] + over;
    over = g[i] >> 26;
    g[i] &= 0x3ffffffu;
  }

  const uint32_t *h = over != 0u ? g : p.h;
  uint32_t words[4] = { h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8 };
  uint64_t sum = 0u;

  for (uint32_t i = 0u; i < 4u; ++i) {
    sum += (uint64_t)words[i] + load(once + 16u + 4u * i);
    store(tag + 4u * i, (uint32_t)sum);
    sum >>= 32;
  }
}

void aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, uint8_t tag[16]) {
  crypt(key, nonce, data, len);
  tag_of(key, nonce, aad, aad_len, data, len, tag);
}

int aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, const uint8_t tag[16]) {
  uint8_t right[16];

  tag_of(key, nonce, aad, aad_len, data, len, right);

  if (memcmp(right, tag, sizeof(right)) != 0) {
    return -1;
  }

  crypt(key, nonce, data, len);

  return 0;
}
