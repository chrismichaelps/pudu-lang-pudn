/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * How peers meet: relays, the directory and the local network.
 */
#include <string.h>

#include "digest.h"
#include "wire.h"

static void labelled(const char *label, const char *text, uint8_t out[32]) {
  char whole[256];

  (void)lab_format(whole, sizeof(whole), "%s|%s", label, text);
  sha256_of(whole, strlen(whole), out);
}

void relay_meeting(const char *root, uint8_t out[32]) { labelled("PUDN-RELAY-V1", root, out); }

void relay_join(char role, const uint8_t id[32], uint8_t out[WIRE_JOIN]) {
  memcpy(out, "PRL2", 4u);
  out[4] = (uint8_t)role;
  memset(out + 5, 0, 32u);

  if (id != NULL) {
    memcpy(out + 5, id, 32u);
  }
}

void directory_key(const uint8_t meeting[32], uint8_t out[32]) {
  char hex[65];

  lab_hex(meeting, 32u, hex);
  labelled("PUDN-DIRECTORY-V1", hex, out);
}

void directory_head(uint8_t *out, char kind, const uint8_t transaction[8], const uint8_t sender[32]) {
  memcpy(out, "PDR1", 4u);
  out[4] = (uint8_t)kind;
  memcpy(out + 5, transaction, 8u);
  memcpy(out + 13, sender, 32u);
}

void directory_find(uint8_t out[DIRECTORY_FIND], const uint8_t transaction[8], const uint8_t sender[32], const uint8_t key[32]) {
  memset(out, 0, DIRECTORY_FIND);
  directory_head(out, 'F', transaction, sender);
  memcpy(out + DIRECTORY_HEAD, key, 32u);
}

void directory_announce(uint8_t out[DIRECTORY_ANNOUNCE], const uint8_t transaction[8], const uint8_t sender[32], const uint8_t key[32], const uint8_t token[8], uint8_t kind,
                        uint16_t port) {
  directory_head(out, 'A', transaction, sender);
  memcpy(out + DIRECTORY_HEAD, key, 32u);
  memcpy(out + 77, token, 8u);
  out[85] = kind;
  out[86] = (uint8_t)(port >> 8);
  out[87] = (uint8_t)port;
}

void directory_address(uint8_t out[18], const uint8_t ip[4], uint16_t port) {
  memset(out, 0, 10u);
  out[10] = 0xffu;
  out[11] = 0xffu;
  memcpy(out + 12, ip, 4u);
  out[16] = (uint8_t)(port >> 8);
  out[17] = (uint8_t)port;
}

int directory_read_reply(const uint8_t *data, size_t len, directory_reply *out) {
  size_t at = DIRECTORY_HEAD + 18u + 8u;

  memset(out, 0, sizeof(*out));

  if (len < at + 2u || memcmp(data, "PDR1R", 5u) != 0) {
    return -1;
  }

  out->seen_port = (uint16_t)((uint32_t)data[DIRECTORY_HEAD + 16u] << 8 | data[DIRECTORY_HEAD + 17u]);
  memcpy(out->token, data + DIRECTORY_HEAD + 18u, 8u);
  out->records = data[at++];

  if (out->records > 16u || len < at + out->records * 19u + 1u) {
    return -1;
  }

  for (uint32_t i = 0u; i < out->records; ++i, at += 19u) {
    out->record_ports[i] = (uint16_t)((uint32_t)data[at + 17u] << 8 | data[at + 18u]);
  }

  out->nodes = data[at++];

  return out->nodes <= 8u && len == at + out->nodes * 50u ? 0 : -1;
}

void lan_announcement(const char *root, uint16_t peer, uint16_t http, lab_text *out) {
  char id[128];
  char hex[65];
  uint8_t tag[32];

  (void)lab_format(id, sizeof(id), WIRE_ID "%s", root);
  labelled("PUDN-LAN-V1", id, tag);
  lab_hex(tag, 32u, hex);
  lab_printf(out, "PUDN2 %s %u %u", hex, peer, http);
}
