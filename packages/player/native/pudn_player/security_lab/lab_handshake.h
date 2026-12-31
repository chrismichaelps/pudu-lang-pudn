/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#ifndef PUDN_LAB_HANDSHAKE_H
#define PUDN_LAB_HANDSHAKE_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define LAB_HELLO_BYTES 72u

/* The object both honest ends hold a link to */
static const char LAB_ROOT[65] = "5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a";

/* Offers exactly one object: the root in user, or LAB_ROOT */
static inline int32_t lab_roots(void *user, uint32_t index, char root_hex[65]) {
  if (index > 0u) {
    return 0;
  }

  (void)snprintf(root_hex, 65u, "%s", user != NULL ? (const char *)user : LAB_ROOT);

  return 1;
}

/* A client hello built by hand from the written format, with a correct proof */
static inline void lab_client_hello(uint8_t hello[LAB_HELLO_BYTES], const uint8_t public_key[32]) {
  uint8_t text[13 + 64], key[32], inner[64 + 8 + 40], outer[64 + 32];

  memcpy(text, "PUDN-LINK-V1|", 13u);
  memcpy(text + 13, LAB_ROOT, 64u);
  (void)pudn_accel_sha256_raw(key, text, sizeof(text));
  memset(hello, 0, LAB_HELLO_BYTES);
  memcpy(hello, "PSW2", 4u);
  hello[7] = (uint8_t)PUDN_CAP_AEAD;
  memcpy(hello + 8, public_key, 32u);
  memset(inner, 0x36, 64u);
  memset(outer, 0x5c, 64u);

  for (int i = 0; i < 32; ++i) {
    inner[i] ^= key[i];
    outer[i] ^= key[i];
  }

  memcpy(inner + 64, "client..", 8u);
  memcpy(inner + 72, hello, 40u);
  (void)pudn_accel_sha256_raw(outer + 64, inner, sizeof(inner));
  (void)pudn_accel_sha256_raw(hello + 40, outer, sizeof(outer));
}

#endif
