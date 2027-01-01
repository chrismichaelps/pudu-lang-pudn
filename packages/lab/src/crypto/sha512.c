/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * SHA-512, after FIPS 180-4.
 */
#include "digest.h"

#include <string.h>

static const uint64_t K[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
  0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
  0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
  0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
  0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
  0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
  0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
  0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static uint64_t turn(uint64_t x, unsigned by) { return x >> by | x << (64u - by); }

static void mix(sha512 *s, const uint8_t *p) {
  uint64_t w[80];
  uint64_t v[8];

  for (uint32_t i = 0u; i < 16u; ++i) {
    w[i] = (uint64_t)p[8u * i] << 56 | (uint64_t)p[8u * i + 1u] << 48 | (uint64_t)p[8u * i + 2u] << 40 | (uint64_t)p[8u * i + 3u] << 32 |
           (uint64_t)p[8u * i + 4u] << 24 | (uint64_t)p[8u * i + 5u] << 16 | (uint64_t)p[8u * i + 6u] << 8 | p[8u * i + 7u];
  }

  for (uint32_t i = 16u; i < 80u; ++i) {
    uint64_t a = turn(w[i - 15u], 1u) ^ turn(w[i - 15u], 8u) ^ w[i - 15u] >> 7;
    uint64_t b = turn(w[i - 2u], 19u) ^ turn(w[i - 2u], 61u) ^ w[i - 2u] >> 6;

    w[i] = w[i - 16u] + a + w[i - 7u] + b;
  }

  memcpy(v, s->state, sizeof(v));

  for (uint32_t i = 0u; i < 80u; ++i) {
    uint64_t t = v[7] + (turn(v[4], 14u) ^ turn(v[4], 18u) ^ turn(v[4], 41u)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
    uint64_t u = (turn(v[0], 28u) ^ turn(v[0], 34u) ^ turn(v[0], 39u)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

    memmove(v + 1, v, 7u * sizeof(v[0]));
    v[4] += t;
    v[0] = t + u;
  }

  for (uint32_t i = 0u; i < 8u; ++i) {
    s->state[i] += v[i];
  }
}

void sha512_begin(sha512 *s) {
  static const uint64_t FIRST[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                     0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };

  memcpy(s->state, FIRST, sizeof(FIRST));
  s->bytes = 0u;
}

void sha512_add(sha512 *s, const void *data, size_t len) {
  const uint8_t *at = (const uint8_t *)data;
  size_t held = (size_t)(s->bytes % 128u);

  s->bytes += len;

  while (len > 0u) {
    size_t take = 128u - held < len ? 128u - held : len;

    memcpy(s->block + held, at, take);
    held += take;
    at += take;
    len -= take;

    if (held == 128u) {
      mix(s, s->block);
      held = 0u;
    }
  }
}

void sha512_end(sha512 *s, uint8_t out[64]) {
  static const uint8_t PAD[128] = { 0x80u };
  uint8_t length[16] = { 0u };
  uint64_t bits = s->bytes * 8u;

  for (uint32_t i = 0u; i < 8u; ++i) {
    length[8u + i] = (uint8_t)(bits >> (56u - 8u * i));
  }

  size_t held = (size_t)(s->bytes % 128u);

  sha512_add(s, PAD, held < 112u ? 112u - held : 240u - held);
  sha512_add(s, length, 16u);

  for (uint32_t i = 0u; i < 64u; ++i) {
    out[i] = (uint8_t)(s->state[i / 8u] >> (56u - 8u * (i % 8u)));
  }
}

void sha512_of(const void *data, size_t len, uint8_t out[64]) {
  sha512 s;

  sha512_begin(&s);
  sha512_add(&s, data, len);
  sha512_end(&s, out);
}
