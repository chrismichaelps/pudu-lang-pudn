/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Writes, reads, judges and orders signed notices. It keeps nothing and asks
 * no clock.
 */
#include <stdio.h>
#include <string.h>
#include "notice.h"
#include "pudn_accel.h"
#include "pudn_format.h"
#include "pudn_player.h"

#define SIGNED_AS "PUDN-NOTICE-V1|"
#define SIGNED_AS_BYTES (sizeof(SIGNED_AS) - 1u)
#define AT_NUMBER 33u

/* What each kind has to say, and must not say */
typedef struct {
  notice_kind kind;
  int names_object;
  int describes_object;             /* With its size and name, and for a time only */
} notice_rule;

static const notice_rule RULES[] = { { NOTICE_CURRENT, 1, 1 }, { NOTICE_WITHDRAWN, 1, 0 }, { NOTICE_ENDED, 0, 0 } };

static const notice_rule *rule_of(notice_kind kind) {
  for (size_t i = 0u; i < sizeof(RULES) / sizeof(RULES[0]); ++i) {
    if (RULES[i].kind == kind) {
      return &RULES[i];
    }
  }

  return NULL;
}

static int is_allowed(const notice *n) {
  const notice_rule *rule = rule_of(n->kind);

  if (rule == NULL || n->number == 0u || n->number > NOTICE_MOST_NUMBER || n->issued > NOTICE_MOST_NUMBER ||
      (n->root[0] != '\0') != rule->names_object || !pudn_text_is_utf8(n->name) || !pudn_text_is_utf8(n->label)) {
    return 0;
  }

  if (!rule->describes_object) {
    return n->expires == 0u && n->meta[0] == '\0' && n->bytes == 0u && n->files == 0u && n->name[0] == '\0';
  }

  return n->expires > n->issued && n->expires - n->issued <= NOTICE_LONGEST_S && n->bytes <= NOTICE_MOST_NUMBER &&
         n->files > 0u && n->name[0] != '\0';
}

static void put_number(uint8_t *out, uint64_t value, size_t bytes) {
  for (size_t i = 0u; i < bytes; ++i) {
    out[i] = (uint8_t)(value >> (8u * (bytes - 1u - i)));
  }
}

static uint64_t take_number(const uint8_t *in, size_t bytes) {
  uint64_t value = 0u;

  for (size_t i = 0u; i < bytes; ++i) {
    value = value << 8 | in[i];
  }

  return value;
}

/* A digest nobody gave is all zeros on the way, and empty here */
static int put_digest(uint8_t out[32], const char *hex) {
  memset(out, 0, 32u);

  if (hex[0] == '\0') {
    return 1;
  }

  if (strlen(hex) != 64u || !pudn_is_digest_hex(hex, 64u)) {
    return 0;
  }

  for (size_t i = 0u; i < 32u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    out[i] = (uint8_t)byte;
  }

  return 1;
}

static void take_digest(const uint8_t in[32], char out[65]) {
  uint8_t any = 0u;

  for (size_t i = 0u; i < 32u; ++i) {
    snprintf(out + 2u * i, 3u, "%02x", in[i]);
    any |= in[i];
  }

  out[any != 0u ? 64u : 0u] = '\0';
}

static void put_words(uint8_t *out, size_t *at, const char *text) {
  size_t len = strlen(text);

  out[(*at)++] = (uint8_t)len;
  memcpy(out + *at, text, len);
  *at += len;
}

static int take_words(const uint8_t *in, size_t len, size_t *at, char *out, size_t cap) {
  size_t size = *at < len ? in[(*at)++] : cap;

  if (size >= cap || size > len - *at || memchr(in + *at, 0, size) != NULL) {
    return 0;
  }

  memcpy(out, in + *at, size);
  out[size] = '\0';
  *at += size;

  return 1;
}

/* What is signed is never anything else that this key could sign */
static size_t signed_text(const uint8_t *body, size_t len, uint8_t out[SIGNED_AS_BYTES + NOTICE_MOST_BYTES]) {
  memcpy(out, SIGNED_AS, SIGNED_AS_BYTES);
  memcpy(out + SIGNED_AS_BYTES, body, len);

  return SIGNED_AS_BYTES + len;
}

size_t notice_sign(notice *n, const uint8_t seed[32], uint8_t out[NOTICE_MOST_BYTES]) {
  uint8_t text[SIGNED_AS_BYTES + NOTICE_MOST_BYTES];
  size_t at = NOTICE_FIXED_BYTES;

  if (!is_allowed(n) || pudn_accel_ed25519_pubkey_raw(out + 1, seed) != 0) {
    return 0u;
  }

  take_digest(out + 1, n->key);
  out[0] = (uint8_t)n->kind;
  put_number(out + AT_NUMBER, n->number, 8u);
  put_number(out + 41, n->issued, 8u);
  put_number(out + 49, n->expires, 8u);

  if (!put_digest(out + 57, n->root) || !put_digest(out + 89, n->meta)) {
    return 0u;
  }

  put_number(out + 121, n->bytes, 8u);
  put_number(out + 129, n->files, 4u);
  put_words(out, &at, n->name);
  put_words(out, &at, n->label);

  size_t len = signed_text(out, at, text);

  return pudn_accel_ed25519_sign_raw(out + at, text, len, seed) == 0 ? at + NOTICE_SEAL_BYTES : 0u;
}

int notice_read(const uint8_t *bytes, size_t len, notice *out) {
  memset(out, 0, sizeof(*out));

  if (len < NOTICE_FIXED_BYTES + 2u + NOTICE_SEAL_BYTES || len > NOTICE_MOST_BYTES) {
    return 0;
  }

  size_t body = len - NOTICE_SEAL_BYTES;
  size_t at = NOTICE_FIXED_BYTES;

  out->kind = (notice_kind)bytes[0];
  take_digest(bytes + 1, out->key);
  out->number = take_number(bytes + AT_NUMBER, 8u);
  out->issued = take_number(bytes + 41, 8u);
  out->expires = take_number(bytes + 49, 8u);
  take_digest(bytes + 57, out->root);
  take_digest(bytes + 89, out->meta);
  out->bytes = take_number(bytes + 121, 8u);
  out->files = (uint32_t)take_number(bytes + 129, 4u);

  return take_words(bytes, body, &at, out->name, sizeof(out->name)) && take_words(bytes, body, &at, out->label, sizeof(out->label)) &&
         at == body && out->key[0] != '\0' && is_allowed(out);
}

int notice_is_signed(const uint8_t *bytes, size_t len) {
  uint8_t text[SIGNED_AS_BYTES + NOTICE_MOST_BYTES];

  if (len < NOTICE_FIXED_BYTES + 2u + NOTICE_SEAL_BYTES || len > NOTICE_MOST_BYTES) {
    return 0;
  }

  size_t body = len - NOTICE_SEAL_BYTES;
  size_t size = signed_text(bytes, body, text);

  return pudn_accel_ed25519_verify_raw(bytes + body, text, size, bytes + 1) == 0;
}

int notice_beats(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len) {
  int ends_a = a[0] == NOTICE_ENDED;
  int ends_b = b[0] == NOTICE_ENDED;
  int order = ends_a - ends_b;

  order = order != 0 || ends_a ? order : memcmp(a + AT_NUMBER, b + AT_NUMBER, 8u);
  order = order != 0 ? order : memcmp(a, b, a_len < b_len ? a_len : b_len);

  return order != 0 ? order > 0 : a_len > b_len;
}

int notice_place(const char *key, char root_hex[65]) {
  char text[96];
  int len = snprintf(text, sizeof(text), "PUDN-CHANNEL-V1|%.64s", key);

  return pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, root_hex) == PUDN_PLAYER_OK;
}
