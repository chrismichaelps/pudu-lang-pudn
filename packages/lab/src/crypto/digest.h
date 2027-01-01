/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The cryptography a PUDN peer needs, written for the laboratory from the
 * public standards. It shares no code with the implementations under test, so a
 * mistake in one of them cannot hide behind the same mistake here. It protects
 * test data only and takes no care against timing.
 */
#ifndef LAB_DIGEST_H
#define LAB_DIGEST_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint32_t state[8];
  uint64_t bytes;
  uint8_t block[64];
} sha256;

void sha256_begin(sha256 *s);
void sha256_add(sha256 *s, const void *data, size_t len);
void sha256_end(sha256 *s, uint8_t out[32]);
void sha256_of(const void *data, size_t len, uint8_t out[32]);
void sha256_hex(const void *data, size_t len, char out[65]);
int sha256_file(const char *path, char out[65]);
/* The parts are read one after the other */
typedef struct { const void *data; size_t len; } digest_part;
void hmac_sha256(const uint8_t key[32], const digest_part *parts, size_t count, uint8_t out[32]);

typedef struct {
  uint64_t state[8];
  uint64_t bytes;
  uint8_t block[128];
} sha512;

void sha512_begin(sha512 *s);
void sha512_add(sha512 *s, const void *data, size_t len);
void sha512_end(sha512 *s, uint8_t out[64]);
void sha512_of(const void *data, size_t len, uint8_t out[64]);
/* Returns 0 only when the signature fits */
int ed25519_verify(const uint8_t signature[64], const void *message, size_t len, const uint8_t key[32]);

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519_public(uint8_t out[32], const uint8_t scalar[32]);

/* data is changed in place; the tag has 16 bytes */
void aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, uint8_t tag[16]);
/* Returns 0 only when the tag fits */
int aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, const uint8_t tag[16]);

#endif
