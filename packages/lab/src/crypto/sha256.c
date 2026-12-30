/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * SHA-256 and HMAC, after FIPS 180-4 and RFC 2104.
 */
#include "digest.h"

#include <string.h>

#include "base.h"

static const uint32_t K[64] = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu,
  0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau,
  0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u,
  0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
  0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
  0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t turn(uint32_t x, unsigned by) { return x >> by | x << (32u - by); }

static void mix(sha256 *s, const uint8_t *p) {
  uint32_t w[64];
  uint32_t v[8];

  for (uint32_t i = 0u; i < 16u; ++i) {
    w[i] = (uint32_t)p[4u * i] << 24 | (uint32_t)p[4u * i + 1u] << 16 | (uint32_t)p[4u * i + 2u] << 8 | p[4u * i + 3u];
  }

  for (uint32_t i = 16u; i < 64u; ++i) {
    uint32_t a = turn(w[i - 15u], 7u) ^ turn(w[i - 15u], 18u) ^ w[i - 15u] >> 3;
    uint32_t b = turn(w[i - 2u], 17u) ^ turn(w[i - 2u], 19u) ^ w[i - 2u] >> 10;

    w[i] = w[i - 16u] + a + w[i - 7u] + b;
  }

  memcpy(v, s->state, sizeof(v));

  for (uint32_t i = 0u; i < 64u; ++i) {
    uint32_t t = v[7] + (turn(v[4], 6u) ^ turn(v[4], 11u) ^ turn(v[4], 25u)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
    uint32_t u = (turn(v[0], 2u) ^ turn(v[0], 13u) ^ turn(v[0], 22u)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

    memmove(v + 1, v, 7u * sizeof(v[0]));
    v[4] += t;
    v[0] = t + u;
  }

  for (uint32_t i = 0u; i < 8u; ++i) {
    s->state[i] += v[i];
  }
}

void sha256_begin(sha256 *s) {
  static const uint32_t FIRST[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };

  memcpy(s->state, FIRST, sizeof(FIRST));
  s->bytes = 0u;
}

void sha256_add(sha256 *s, const void *data, size_t len) {
  const uint8_t *at = (const uint8_t *)data;
  size_t held = (size_t)(s->bytes % 64u);

  s->bytes += len;

  while (len > 0u) {
    size_t take = 64u - held < len ? 64u - held : len;

    memcpy(s->block + held, at, take);
    held += take;
    at += take;
    len -= take;

    if (held == 64u) {
      mix(s, s->block);
      held = 0u;
    }
  }
}

void sha256_end(sha256 *s, uint8_t out[32]) {
  static const uint8_t PAD[64] = { 0x80u };
  uint8_t length[8];
  uint64_t bits = s->bytes * 8u;

  for (uint32_t i = 0u; i < 8u; ++i) {
    length[i] = (uint8_t)(bits >> (56u - 8u * i));
  }

  size_t held = (size_t)(s->bytes % 64u);

  sha256_add(s, PAD, held < 56u ? 56u - held : 120u - held);
  sha256_add(s, length, 8u);

  for (uint32_t i = 0u; i < 32u; ++i) {
    out[i] = (uint8_t)(s->state[i / 4u] >> (24u - 8u * (i % 4u)));
  }
}

void sha256_of(const void *data, size_t len, uint8_t out[32]) {
  sha256 s;

  sha256_begin(&s);
  sha256_add(&s, data, len);
  sha256_end(&s, out);
}

void sha256_hex(const void *data, size_t len, char out[65]) {
  uint8_t digest[32];

  sha256_of(data, len, digest);
  lab_hex(digest, sizeof(digest), out);
}

void hmac_sha256(const uint8_t key[32], const digest_part *parts, size_t count, uint8_t out[32]) {
  uint8_t pad[64];
  sha256 s;

  memset(pad, 0x36, sizeof(pad));

  for (uint32_t i = 0u; i < 32u; ++i) {
    pad[i] ^= key[i];
  }

  sha256_begin(&s);
  sha256_add(&s, pad, sizeof(pad));

  for (size_t i = 0u; i < count; ++i) {
    sha256_add(&s, parts[i].data, parts[i].len);
  }

  sha256_end(&s, out);

  for (uint32_t i = 0u; i < 64u; ++i) {
    pad[i] ^= 0x36u ^ 0x5cu;
  }

  sha256_begin(&s);
  sha256_add(&s, pad, sizeof(pad));
  sha256_add(&s, out, 32u);
  sha256_end(&s, out);
}

int sha256_file(const char *path, char out[65]) {
  uint8_t part[16384];
  uint8_t digest[32];
  sha256 s;
  int broken = 0;
  FILE *fp = fopen(path, "rbe");

  if (fp == NULL) {
    return -1;
  }

  sha256_begin(&s);

  while (!broken && !feof(fp)) {
    size_t got = fread(part, 1u, sizeof(part), fp);

    broken = ferror(fp);
    sha256_add(&s, part, got);
  }

  fclose(fp);
  sha256_end(&s, digest);
  lab_hex(digest, sizeof(digest), out);

  return broken ? -1 : 0;
}
