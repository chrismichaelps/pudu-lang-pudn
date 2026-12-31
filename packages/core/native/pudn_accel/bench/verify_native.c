/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * RFC cryptographic test vectors and adversarial verification for libpudn_accel.
 */
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "pudn_accel.h"

/* Copy verified output span and check boundary rejection */
static void read_out(uint8_t *dst, int32_t len) {
  assert(pudn_accel_output_len() == len);

  for (int32_t i = 0; i < len; ++i) {
    int32_t b = pudn_accel_output_byte(i);

    assert(b >= 0 && b <= 255);
    dst[i] = (uint8_t)b;
  }

  assert(pudn_accel_output_byte(-1) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_output_byte(len) == PUDN_RC_INVALID_ARG);
}

/*
 * Checks arena invalid-argument and overflow guards.
 */
static void verify_staging_bounds(void) {
  assert(pudn_accel_stage_a(0) == 0);
  assert(pudn_accel_stage_a(-1) == 0);
  assert(pudn_accel_stage_a((int32_t)PUDN_ACCEL_MAX_STAGE_BYTES + 1) == 0);
  assert(pudn_accel_stage_b(0) == 0);
  assert(pudn_accel_stage_b(-42) == 0);
  printf("  [OK] Staging arena bounds & overflow guards\n");
}

/*
 * Checks FIPS 180-4 SHA-256 vectors and Merkle odd promotion.
 */
static void verify_sha256_and_merkle(void) {
  /* Empty input SHA-256 */
  const uint8_t empty_sha[32] = {
    0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
    0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
  };

  assert(pudn_accel_sha256_stage_a(0) == PUDN_RC_OK);

  uint8_t out[32];

  read_out(out, 32);
  assert(memcmp(out, empty_sha, 32) == 0);

  /* FIPS 180-4 56-byte message ("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
     triggers the two-block 128-byte tail padding branch cleanly. */
  const char *msg56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  const uint8_t expected56[32] = {
    0x24,0x8d,0x6a,0x61,0xd2,0x06,0x38,0xb8,0xe5,0xc0,0x26,0x93,0x0c,0x3e,0x60,0x39,
    0xa3,0x3c,0xe4,0x59,0x64,0xff,0x21,0x67,0xf6,0xec,0xed,0xd4,0x19,0xdb,0x06,0xc1
  };
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(56);

  memcpy(sa, msg56, 56);
  assert(pudn_accel_sha256_stage_a(56) == PUDN_RC_OK);
  read_out(out, 32);
  assert(memcmp(out, expected56, 32) == 0);
  assert(pudn_accel_sha256_stage_a(-1) == PUDN_RC_INVALID_ARG);

  /* Merkle batch edge cases: negative, 0, 1, 5 leaves */
  assert(pudn_accel_merkle_root_batch(-1) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_merkle_root_batch(0) == PUDN_RC_OK);

  uint8_t empty_root[32];

  read_out(empty_root, 32);

  sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(5 * 64);

  for (int i = 0; i < 5 * 64; ++i) {
    sa[i] = (uint8_t)("0123456789abcdef"[(i + i / 64) & 15]);
  }

  assert(pudn_accel_merkle_root_batch(1) == PUDN_RC_OK);

  uint8_t root1[32];

  read_out(root1, 32);
  assert(memcmp(root1, empty_root, 32) != 0);

  assert(pudn_accel_merkle_root_batch(5) == PUDN_RC_OK);

  uint8_t root5[32];

  read_out(root5, 32);
  assert(memcmp(root5, root1, 32) != 0);
  printf("  [OK] FIPS 180-4 SHA-256 (empty, 56-byte 2-block tail) & Merkle batch edge cases\n");
}

/*
 * Checks RFC 4231 Test Case 1 and oversized key hashing.
 */
static void verify_rfc4231_hmac(void) {
  uint8_t key[20];

  memset(key, 0x0bu, sizeof(key));

  const char *data = "Hi There";
  const uint8_t expected[32] = {
    0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,
    0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7
  };
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(20);
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(8);

  memcpy(sa, key, 20);
  memcpy(sb, data, 8);
  assert(pudn_accel_hmac_sha256(20, 8) == PUDN_RC_OK);

  uint8_t mac[32];

  read_out(mac, 32);
  assert(memcmp(mac, expected, 32) == 0);

  /* RFC 4231 Test Case 6: 131-byte key (> 64-byte SHA-256 block size) */
  uint8_t big_key[131];

  memset(big_key, 0xaa, sizeof(big_key));

  const char *msg6 = "Test Using Larger Than Block-Size Key - Hash Key First";
  const uint8_t expected6[32] = {
    0x60,0xe4,0x31,0x59,0x1e,0xe0,0xb6,0x7f,0x0d,0x8a,0x26,0xaa,0xcb,0xf5,0xb7,0x7f,
    0x8e,0x0b,0xc6,0x21,0x37,0x28,0xc5,0x14,0x05,0x46,0x04,0x0f,0x0e,0xe3,0x7f,0x54
  };

  sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(131);
  sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b((int32_t)strlen(msg6));
  memcpy(sa, big_key, 131);
  memcpy(sb, msg6, strlen(msg6));
  assert(pudn_accel_hmac_sha256(131, (int32_t)strlen(msg6)) == PUDN_RC_OK);
  read_out(mac, 32);
  assert(memcmp(mac, expected6, 32) == 0);
  assert(pudn_accel_hmac_sha256(-1, 8) == PUDN_RC_INVALID_ARG);
  printf("  [OK] RFC 4231 HMAC-SHA256 Test Cases 1 & 6 (including >64-byte key hashing)\n");
}

/*
 * Checks RFC 8439 Section 2.8.2 vector, empty plaintext, and tamper rejection.
 */
static void verify_rfc8439_aead(void) {
  const uint8_t key[32] = {
    0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f,
    0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f
  };
  const uint8_t nonce[12] = {
    0x07,0x00,0x00,0x00, 0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47
  };
  const uint8_t aad[12] = {
    0x50,0x51,0x52,0x53,0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
  };
  const char *pt_str =
    "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
  int32_t pt_len = (int32_t)strlen(pt_str);

  assert(pt_len == 114);

  const uint8_t expected_tag[16] = {
    0x1a,0xe1,0x0b,0x59,0x4f,0x09,0xe2,0x6a,0x7e,0x90,0x2e,0xcb,0xd0,0x60,0x06,0x91
  };
  const uint8_t expected_ct_prefix[16] = {
    0xd3,0x1a,0x8d,0x34,0x64,0x8e,0x60,0xdb,0x7b,0x86,0xaf,0xbc,0x53,0xef,0x7e,0xc2
  };

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(32 + 12 + 12);
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(pt_len);

  memcpy(sa, key, 32);
  memcpy(sa + 32, nonce, 12);
  memcpy(sa + 44, aad, 12);
  memcpy(sb, pt_str, (size_t)pt_len);

  assert(pudn_accel_aead_seal(pt_len, 12) == PUDN_RC_OK);

  uint8_t sealed[114 + 16];

  read_out(sealed, pt_len + 16);
  assert(memcmp(sealed, expected_ct_prefix, 16) == 0);
  assert(memcmp(sealed + pt_len, expected_tag, 16) == 0);

  sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(pt_len + 16);
  memcpy(sb, sealed, (size_t)(pt_len + 16));
  assert(pudn_accel_aead_open(pt_len, 12) == PUDN_RC_OK);

  uint8_t opened[114];

  read_out(opened, pt_len);
  assert(memcmp(opened, pt_str, (size_t)pt_len) == 0);

  /* Ciphertext tamper must fail and clear output_len */
  sb[5] ^= 0x01u;
  assert(pudn_accel_aead_open(pt_len, 12) == PUDN_RC_AUTH_FAILED);
  assert(pudn_accel_output_len() == 0);
  sb[5] ^= 0x01u;

  /* Tag tamper must fail */
  sb[pt_len + 15] ^= 0x80u;
  assert(pudn_accel_aead_open(pt_len, 12) == PUDN_RC_AUTH_FAILED);
  sb[pt_len + 15] ^= 0x80u;

  /* AAD tamper must fail */
  sa[44] ^= 0x01u;
  assert(pudn_accel_aead_open(pt_len, 12) == PUDN_RC_AUTH_FAILED);
  sa[44] ^= 0x01u;

  /* Empty plaintext authenticating AAD only */
  assert(pudn_accel_aead_seal(0, 12) == PUDN_RC_OK);

  uint8_t empty_tag[16];

  read_out(empty_tag, 16);
  memcpy(sb, empty_tag, 16);
  assert(pudn_accel_aead_open(0, 12) == PUDN_RC_OK);
  assert(pudn_accel_output_len() == 0);
  printf("  [OK] RFC 8439 ChaCha20-Poly1305 AEAD vector, empty plaintext, & ct/tag/AAD tamper checks\n");
}

/*
 * Checks RFC 5869 Test Cases 1 and 3 plus boundary rejections.
 */
/* RFC 8018 with the usual test inputs, and with the longest ones allowed */
static void verify_stretch(void) {
  static const struct { const char *secret; const char *salt; uint32_t rounds; uint8_t want[32]; } CASES[] = {
    { "password", "salt", 1u, { 0x12u, 0x0fu, 0xb6u, 0xcfu, 0xfcu, 0xf8u, 0xb3u, 0x2cu, 0x43u, 0xe7u, 0x22u, 0x52u, 0x56u, 0xc4u, 0xf8u, 0x37u, 0xa8u, 0x65u, 0x48u, 0xc9u, 0x2cu, 0xccu, 0x35u, 0x48u, 0x08u, 0x05u, 0x98u, 0x7cu, 0xb7u, 0x0bu, 0xe1u, 0x7bu } },
    { "password", "salt", 4096u, { 0xc5u, 0xe4u, 0x78u, 0xd5u, 0x92u, 0x88u, 0xc8u, 0x41u, 0xaau, 0x53u, 0x0du, 0xb6u, 0x84u, 0x5cu, 0x4cu, 0x8du, 0x96u, 0x28u, 0x93u, 0xa0u, 0x01u, 0xceu, 0x4eu, 0x11u, 0xa4u, 0x96u, 0x38u, 0x73u, 0xaau, 0x98u, 0x13u, 0x4au } },
    { "0000000000000000000000000000000000000000000000000000000000000000", "ssssssssssssssssssssssssssssssssssssssssssssssss", 3u, { 0x64u, 0x01u, 0xd6u, 0xa9u, 0xceu, 0xb3u, 0x2cu, 0xf5u, 0x82u, 0xeau, 0x68u, 0x98u, 0xeeu, 0x03u, 0x20u, 0x87u, 0x37u, 0xbfu, 0xbdu, 0xc0u, 0x35u, 0x6au, 0xbcu, 0xa7u, 0x46u, 0xd3u, 0x39u, 0x6bu, 0x54u, 0xe3u, 0x75u, 0x78u } }
  };
  uint8_t out[32];

  for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); ++i) {
    assert(pudn_accel_stretch_sha256(out, (const uint8_t *)CASES[i].secret, strlen(CASES[i].secret), (const uint8_t *)CASES[i].salt, strlen(CASES[i].salt), CASES[i].rounds) == PUDN_RC_OK);
    assert(memcmp(out, CASES[i].want, sizeof(out)) == 0);
  }

  assert(pudn_accel_stretch_sha256(out, out, 65u, out, 4u, 1u) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_stretch_sha256(out, out, 4u, out, 49u, 1u) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_stretch_sha256(out, out, 4u, out, 4u, 0u) == PUDN_RC_INVALID_ARG);
}

static void verify_rfc5869_hkdf(void) {
  uint8_t ikm[22];

  memset(ikm, 0x0bu, sizeof(ikm));

  const uint8_t salt[13] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c};
  const uint8_t info[10] = {0xf0,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9};
  const uint8_t expected1[42] = {
    0x3c,0xb2,0x5f,0x25,0xfa,0xac,0xd5,0x7a,0x90,0x43,0x4f,0x64,0xd0,0x36,0x2f,0x2a,
    0x2d,0x2d,0x0a,0x90,0xcf,0x1a,0x5a,0x4c,0x5d,0xb0,0x2d,0x56,0xec,0xc4,0xc5,0xbf,
    0x34,0x00,0x72,0x08,0xd5,0xb8,0x87,0x18,0x58,0x65
  };

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(22 + 13 + 10);

  memcpy(sa, ikm, 22);
  memcpy(sa + 22, salt, 13);
  memcpy(sa + 35, info, 10);
  assert(pudn_accel_hkdf_sha256(22, 13, 10, 42) == PUDN_RC_OK);

  uint8_t okm[42];

  read_out(okm, 42);
  assert(memcmp(okm, expected1, 42) == 0);

  /* RFC 5869 Appendix A.3 Test Case 3: zero-length salt and zero-length info */
  const uint8_t expected3[42] = {
    0x8d,0xa4,0xe7,0x75,0xa5,0x63,0xc1,0x8f,0x71,0x5f,0x80,0x2a,0x06,0x3c,0x5a,0x31,
    0xb8,0xa1,0x1f,0x5c,0x5e,0xe1,0x87,0x9e,0xc3,0x45,0x4e,0x5f,0x3c,0x73,0x8d,0x2d,
    0x9d,0x20,0x13,0x95,0xfa,0xa4,0xb6,0x1a,0x96,0xc8
  };

  assert(pudn_accel_hkdf_sha256(22, 0, 0, 42) == PUDN_RC_OK);
  read_out(okm, 42);
  assert(memcmp(okm, expected3, 42) == 0);

  assert(pudn_accel_hkdf_sha256(0, 0, 0, 32) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_hkdf_sha256(22, 0, 0, 0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_hkdf_sha256(22, 0, 0, 4097) == PUDN_RC_INVALID_ARG);
  printf("  [OK] RFC 5869 HKDF-SHA256 Test Cases 1 & 3 and bounds rejections\n");
}

/*
 * Tests empty, RLE overlap, bomb cap, and malformed LZ streams.
 */
static void verify_lz_and_entropy(void) {
  /* Empty input round-trip */
  assert(pudn_accel_compressibility_score(0) == 0);

  int32_t empty_clen = pudn_accel_lz_compress(0);

  assert(empty_clen == 4);

  uint8_t empty_comp[4];

  read_out(empty_comp, 4);

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(4);

  memcpy(sa, empty_comp, 4);
  assert(pudn_accel_lz_decompress(4, 16) == 0);

  /* Overlapping RLE run (4096 identical 'A' bytes -> dist == 1 overlap) */
  uint8_t rle[4096];

  memset(rle, 'A', sizeof(rle));
  sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(4096);
  memcpy(sa, rle, 4096);
  assert(pudn_accel_compressibility_score(4096) == 0);

  int32_t rle_clen = pudn_accel_lz_compress(4096);

  assert(rle_clen > 4 && rle_clen < 200);

  uint8_t rle_comp[256];

  read_out(rle_comp, rle_clen);
  memcpy(sa, rle_comp, (size_t)rle_clen);
  assert(pudn_accel_lz_decompress(rle_clen, 1024) == PUDN_RC_OVERFLOW);
  assert(pudn_accel_lz_decompress(rle_clen, 4096) == 4096);

  uint8_t rle_dec[4096];

  read_out(rle_dec, 4096);
  assert(memcmp(rle_dec, rle, 4096) == 0);

  /* Adversarial malformed streams: truncated header, dist == 0, dist > op, truncated literal */
  assert(pudn_accel_lz_decompress(3, 1024) == PUDN_RC_INVALID_ARG);

  uint8_t bad_dist0[9] = { 10, 0, 0, 0, 0x00, 'X', 0x82, 0x00, 0x00 };

  memcpy(sa, bad_dist0, sizeof(bad_dist0));
  assert(pudn_accel_lz_decompress((int32_t)sizeof(bad_dist0), 64) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_output_len() == 0);

  uint8_t bad_dist_oob[9] = { 10, 0, 0, 0, 0x00, 'X', 0x82, 0x05, 0x00 };

  memcpy(sa, bad_dist_oob, sizeof(bad_dist_oob));
  assert(pudn_accel_lz_decompress((int32_t)sizeof(bad_dist_oob), 64) == PUDN_RC_INVALID_ARG);

  uint8_t bad_trunc_lit[6] = { 10, 0, 0, 0, 0x09, 'A' };

  memcpy(sa, bad_trunc_lit, sizeof(bad_trunc_lit));
  assert(pudn_accel_lz_decompress((int32_t)sizeof(bad_trunc_lit), 64) == PUDN_RC_INVALID_ARG);
  printf("  [OK] LZ77 empty/RLE overlap, bomb guard, and malformed stream rejection\n");
}

/*
 * Tests triple-erasure (6,3) recovery, duplicate index, and overflow guards.
 */
static void verify_reed_solomon(void) {
  const int32_t k = 6, m = 3, slen = 192;
  uint8_t orig[6 * 192];

  for (int i = 0; i < k * slen; ++i) {
    orig[i] = (uint8_t)((i * 97 + 13) & 0xFF);
  }

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(k * slen);

  memcpy(sa, orig, (size_t)(k * slen));
  assert(pudn_accel_rs_encode(k, m, slen) == PUDN_RC_OK);

  uint8_t parity[3 * 192];

  read_out(parity, m * slen);

  /* Drop 3 data shards simultaneously (0, 2, 5); reconstruct from data[1,3,4] + parity[0,1,2] */
  sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(k * slen);

  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(k);

  memcpy(sa + 0 * slen, orig + 1 * slen, (size_t)slen);
  memcpy(sa + 1 * slen, orig + 3 * slen, (size_t)slen);
  memcpy(sa + 2 * slen, orig + 4 * slen, (size_t)slen);
  memcpy(sa + 3 * slen, parity + 0 * slen, (size_t)slen);
  memcpy(sa + 4 * slen, parity + 1 * slen, (size_t)slen);
  memcpy(sa + 5 * slen, parity + 2 * slen, (size_t)slen);
  sb[0] = 1; sb[1] = 3; sb[2] = 4; sb[3] = 6; sb[4] = 7; sb[5] = 8;

  assert(pudn_accel_rs_reconstruct(k, m, slen) == PUDN_RC_OK);

  uint8_t recovered[6 * 192];

  read_out(recovered, k * slen);
  assert(memcmp(recovered, orig, (size_t)(k * slen)) == 0);

  /* Duplicate index rejected */
  sb[1] = 1;
  assert(pudn_accel_rs_reconstruct(k, m, slen) == PUDN_RC_INVALID_ARG);

  /* Out-of-range index rejected */
  sb[1] = 9;
  assert(pudn_accel_rs_reconstruct(k, m, slen) == PUDN_RC_INVALID_ARG);

  /* Multiplication overflow guard */
  assert(pudn_accel_rs_encode(64, 1, 100000000) == PUDN_RC_OVERFLOW);
  assert(pudn_accel_rs_reconstruct(64, 1, 100000000) == PUDN_RC_OVERFLOW);
  printf("  [OK] Cauchy Reed-Solomon (6,3) triple-erasure recovery & duplicate/overflow guards\n");
}

/*
 * Checks Haversine antipodes, poles, negative hemisphere quantization, and bounds.
 */
static void verify_geo(void) {
  assert(pudn_accel_geo_distance_m(0, 0, 0, 0) == 0);

  int32_t nyc_lon = pudn_accel_geo_distance_m(40712800, -74006000, 51507400, -127800);

  assert(nyc_lon > 5550000 && nyc_lon < 5600000);

  /* Exact antipodes: half circumference ~ 20,015 km (no NaN) */
  int32_t antipode = pudn_accel_geo_distance_m(0, 0, 0, 180000000);

  assert(antipode > 20000000 && antipode < 20030000);

  /* Pole-to-pole */
  int32_t poles = pudn_accel_geo_distance_m(90000000, 0, -90000000, 0);

  assert(poles > 20000000 && poles < 20030000);

  /* Out-of-bounds latitude */
  assert(pudn_accel_geo_distance_m(91000000, 0, 0, 0) == PUDN_RC_INVALID_ARG);

  /* Symmetric negative hemisphere floor quantization */
  assert(pudn_accel_geo_quantize_e6(40712800, 1000000) == 40500000);
  assert(pudn_accel_geo_quantize_e6(-100000, 1000000) == -500000);
  assert(pudn_accel_geo_quantize_e6(0, 0) == PUDN_RC_INVALID_ARG);
  printf("  [OK] WGS-84 Haversine (NYC-LON, antipodes, poles) & symmetric privacy quantization\n");
}

/*
 * Checks Bloom capacity guards and custody overflow/idempotence.
 */
static void verify_bloom_and_custody(void) {
  assert(pudn_accel_bloom_init(32) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_bloom_init(4096) == PUDN_RC_OK);
  assert(pudn_accel_bloom_insert_stage_a(0) == PUDN_RC_INVALID_ARG);

  assert(pudn_accel_custody_init(0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_custody_init(100) == PUDN_RC_OK);
  assert(pudn_accel_custody_ack_range(10, 20) == PUDN_RC_OK);

  /* Overlapping idempotent ACK */
  assert(pudn_accel_custody_ack_range(20, 20) == PUDN_RC_OK);
  assert(pudn_accel_custody_acked_count() == 30);

  /* Overflow / out-of-bounds range */
  assert(pudn_accel_custody_ack_range(90, 20) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_custody_ack_range(INT32_MAX, 1) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_custody_is_acked(100) == PUDN_RC_INVALID_ARG);
  printf("  [OK] Bloom capacity bounds & Custody overlap/overflow guards\n");
}

static int from_hex(const char *hex, uint8_t *out, size_t max_bytes) {
  size_t n = strlen(hex);

  if ((n & 1u) != 0u || (n / 2u) > max_bytes) {
    return -1;
  }

  for (size_t i = 0u; i < n / 2u; ++i) {
    unsigned hi = (unsigned)hex[i * 2u];
    unsigned lo = (unsigned)hex[i * 2u + 1u];
    unsigned vh = (hi >= 'a') ? (hi - 'a' + 10u) : (hi >= 'A' ? (hi - 'A' + 10u) : (hi - '0'));
    unsigned vl = (lo >= 'a') ? (lo - 'a' + 10u) : (lo >= 'A' ? (lo - 'A' + 10u) : (lo - '0'));

    out[i] = (uint8_t)((vh << 4) | vl);
  }

  return (int)(n / 2u);
}

static void verify_curve25519_rfcs(void) {
  /* RFC 7748 Section 6.1 X25519 Diffie-Hellman test vector */
  uint8_t alice_sk[32], alice_pk[32], bob_sk[32], bob_pk[32], expected_ss[32];
  uint8_t got_ap[32], got_bp[32], ss_ab[32], ss_ba[32];

  assert(from_hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_sk, 32) == 32);
  assert(from_hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pk, 32) == 32);
  assert(from_hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_sk, 32) == 32);
  assert(from_hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pk, 32) == 32);
  assert(from_hex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", expected_ss, 32) == 32);

  assert(pudn_accel_x25519_base_raw(got_ap, alice_sk) == PUDN_RC_OK);
  assert(pudn_accel_x25519_base_raw(got_bp, bob_sk) == PUDN_RC_OK);
  assert(memcmp(got_ap, alice_pk, 32) == 0);
  assert(memcmp(got_bp, bob_pk, 32) == 0);
  assert(pudn_accel_x25519_raw(ss_ab, alice_sk, bob_pk) == PUDN_RC_OK);
  assert(pudn_accel_x25519_raw(ss_ba, bob_sk, alice_pk) == PUDN_RC_OK);
  assert(memcmp(ss_ab, expected_ss, 32) == 0);
  assert(memcmp(ss_ba, expected_ss, 32) == 0);

  /* RFC 8032 Section 7.1 Ed25519 TEST 1 (empty message) */
  uint8_t ed_seed[32], ed_pub_exp[32], ed_sig_exp[64], ed_pub[32], ed_sig[64];

  assert(from_hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", ed_seed, 32) == 32);
  assert(from_hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", ed_pub_exp, 32) == 32);
  assert(from_hex(
    "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
    "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
    ed_sig_exp, 64) == 64);

  assert(pudn_accel_ed25519_pubkey_raw(ed_pub, ed_seed) == PUDN_RC_OK);
  assert(memcmp(ed_pub, ed_pub_exp, 32) == 0);
  assert(pudn_accel_ed25519_sign_raw(ed_sig, (const uint8_t *)"", 0u, ed_seed) == PUDN_RC_OK);
  assert(memcmp(ed_sig, ed_sig_exp, 64) == 0);
  assert(pudn_accel_ed25519_verify_raw(ed_sig, (const uint8_t *)"", 0u, ed_pub) == PUDN_RC_OK);

  /* Tampered signature bit must be rejected */
  ed_sig[0] ^= 0x01u;
  assert(pudn_accel_ed25519_verify_raw(ed_sig, (const uint8_t *)"", 0u, ed_pub) == PUDN_RC_AUTH_FAILED);

  /* The same words must have one signature only: S plus the order of the group fits the equation too */
  static const uint8_t ORDER[32] = { 0xedu, 0xd3u, 0xf5u, 0x5cu, 0x1au, 0x63u, 0x12u, 0x58u, 0xd6u, 0x9cu, 0xf7u, 0xa2u, 0xdeu, 0xf9u, 0xdeu, 0x14u,
                                     0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x10u };
  uint32_t carry = 0u;

  memcpy(ed_sig, ed_sig_exp, 64);

  for (int i = 0; i < 32; ++i) {
    carry += (uint32_t)ed_sig[32 + i] + ORDER[i];
    ed_sig[32 + i] = (uint8_t)carry;
    carry >>= 8;
  }

  assert(carry == 0u);
  assert(pudn_accel_ed25519_verify_raw(ed_sig, (const uint8_t *)"", 0u, ed_pub) == PUDN_RC_AUTH_FAILED);

  /* Staged FFI round-trip for Ed25519 */
  const uint8_t msg[3] = { 'p', 'u', 'd' };
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(32);
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(96);

  memcpy(sa, msg, 3u);
  memcpy(sb, ed_seed, 32u);
  assert(pudn_accel_ed25519_sign(3) == PUDN_RC_OK);
  assert(pudn_accel_output_len() == 64);
  read_out(ed_sig, 64);
  memcpy(sa, msg, 3u);
  memcpy(sb, ed_pub, 32u);
  memcpy(sb + 32, ed_sig, 64u);
  assert(pudn_accel_ed25519_verify(3) == PUDN_RC_OK);
  printf("  [OK] RFC 7748 X25519 & RFC 8032 Ed25519 vectors + tamper rejection\n");
}

int main(void) {
  assert(pudn_accel_abi_version() == PUDN_ACCEL_ABI_VERSION);
  verify_staging_bounds();
  verify_sha256_and_merkle();
  verify_rfc4231_hmac();
  verify_rfc8439_aead();
  verify_stretch();
  verify_rfc5869_hkdf();
  verify_curve25519_rfcs();
  verify_lz_and_entropy();
  verify_reed_solomon();
  verify_geo();
  verify_bloom_and_custody();
  printf("ALL NATIVE C11 ADVERSARIAL & RFC VERIFICATION VECTORS PASSED.\n");

  return 0;
}
