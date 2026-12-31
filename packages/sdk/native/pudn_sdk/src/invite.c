/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "invite.h"
#include "pudn_accel.h"

#define INVITE_MARK "drop/v1/"
#define INVITE_SALT "PUDN-DROP-V1"
#define INVITE_ROUNDS 600000u
#define GROUP 4u

/* Without I, L, O and U, which are easily taken for something else */
static const char SYMBOLS[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static char check_symbol(const char *code, size_t len) {
  uint32_t sum = 0u;

  for (size_t i = 0u; i < len; ++i) {
    sum += (uint32_t)(2u * i + 1u) * (uint32_t)(strchr(SYMBOLS, code[i]) - SYMBOLS);
  }

  return SYMBOLS[sum % 32u];
}

int32_t sdk_invite_make(int stays_open, char code[SDK_CODE_BYTES]) {
  uint8_t noise[SDK_CODE_LONG];
  size_t len = (stays_open ? SDK_CODE_LONG : SDK_CODE_SHORT) - 1u;

  if (sdk_random(noise, sizeof(noise)) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_IO;
  }

  for (size_t i = 0u; i < len; ++i) {
    code[i] = SYMBOLS[noise[i] % 32u];
  }

  code[len] = check_symbol(code, len);
  code[len + 1u] = '\0';

  return PUDN_SDK_OK;
}

/* Lower case, spaces, dashes and look-alikes are all forgiven */
static size_t read_code(const char *text, size_t len, char code[SDK_CODE_BYTES]) {
  size_t n = 0u;

  for (size_t i = 0u; i < len; ++i) {
    char c = text[i] >= 'a' && text[i] <= 'z' ? (char)(text[i] - 'a' + 'A') : text[i];

    if (c == ' ' || c == '-' || c == '\t' || c == '\r' || c == '\n') {
      continue;
    }

    c = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;

    if (c == '\0' || strchr(SYMBOLS, c) == NULL || n == SDK_CODE_LONG) {
      return 0u;
    }

    code[n++] = c;
  }

  code[n] = '\0';

  return (n == SDK_CODE_SHORT || n == SDK_CODE_LONG) && check_symbol(code, n - 1u) == code[n - 1u] ? n : 0u;
}

static void read_hint(sdk_invite *out, const char *key, const char *value) {
  pudn_parsed_uri *hints = &out->hints;
  pudn_endpoint ep;
  char address[PUDN_NET_ENDPOINT_BYTES];

  if (strcmp(key, "name") == 0) {
    snprintf(hints->name, sizeof(hints->name), "%s", value);

    return;
  }

  if (strcmp(key, "at") == 0) {
    size_t digits = strspn(value, "0123456789");

    out->at = digits > 0u && digits < 17u && value[digits] == '\0' ? strtoull(value, NULL, 10) : 0u;

    return;
  }

  if (strcmp(key, "circle") == 0) {
    out->circle = strcmp(value, "1") == 0;

    return;
  }

  if (pudn_endpoint_parse(value, &ep) != PUDN_PLAYER_OK) {
    return;
  }

  pudn_endpoint_format(&ep, address);

  if (strcmp(key, "peer") == 0 && hints->peer_count < PUDN_URI_MAX_PEERS) {
    memcpy(hints->peers[hints->peer_count++], address, sizeof(address));
  } else if (strcmp(key, "relay") == 0 && hints->relay_count < PUDN_URI_MAX_RELAYS) {
    memcpy(hints->relays[hints->relay_count++], address, sizeof(address));
  }
}

void sdk_invite_items(const char *p, sdk_invite *out) {
  char key[8];
  char value[256];

  while (*p == '?' || *p == '&') {
    size_t item = strcspn(++p, "&# \t\r\n");
    size_t name = strcspn(p, "=& \t\r\n");

    if (name < item && name < sizeof(key)) {
      memcpy(key, p, name);
      key[name] = '\0';

      if (pudn_percent_decode(p + name + 1u, item - name - 1u, value, sizeof(value)) == PUDN_PLAYER_OK) {
        read_hint(out, key, value);
      }
    }

    p += item;
  }
}

int32_t sdk_invite_read(const char *text, sdk_invite *out) {
  memset(out, 0, sizeof(*out));

  const char *mark = strstr(text, INVITE_MARK);
  const char *p = mark != NULL ? mark + sizeof(INVITE_MARK) - 1u : text;
  size_t len = mark != NULL ? strcspn(p, "?# \t\r\n") : strlen(p);

  if (read_code(p, len, out->code) == 0u) {
    return PUDN_SDK_ERR_ARG;
  }

  if (mark != NULL) {
    sdk_invite_items(p + len, out);
  }

  return PUDN_SDK_OK;
}

int32_t sdk_invite_root(const char *code, char root_hex[65]) {
  uint8_t root[32];

  if (pudn_accel_stretch_sha256(root, (const uint8_t *)code, strlen(code), (const uint8_t *)INVITE_SALT, sizeof(INVITE_SALT) - 1u, INVITE_ROUNDS) != 0) {
    return PUDN_SDK_ERR_ARG;
  }

  for (size_t i = 0u; i < sizeof(root); ++i) {
    snprintf(root_hex + 2u * i, 3u, "%02x", root[i]);
  }

  return PUDN_SDK_OK;
}

void sdk_invite_hints(const pudn_parsed_uri *hints, const char *sep, pudn_buf *out) {
  if (hints->name[0] != '\0') {
    pudn_buf_printf(out, "%sname=", sep);
    pudn_percent_encode(out, hints->name, 0);
    sep = "&";
  }

  for (uint32_t i = 0u; i < hints->relay_count; ++i, sep = "&") {
    pudn_buf_printf(out, "%srelay=", sep);
    pudn_endpoint_escape(out, hints->relays[i]);
  }

  for (uint32_t i = 0u; i < hints->peer_count; ++i, sep = "&") {
    pudn_buf_printf(out, "%speer=", sep);
    pudn_endpoint_escape(out, hints->peers[i]);
  }
}

int32_t sdk_invite_link(const char *code, const pudn_parsed_uri *hints, pudn_buf *out) {
  pudn_buf_printf(out, "pudn://%s%s", INVITE_MARK, code);
  sdk_invite_hints(hints, "?", out);

  return out->failed ? PUDN_SDK_ERR_OOM : PUDN_SDK_OK;
}

void sdk_invite_show(const char *code, char out[SDK_CODE_BYTES + 8u]) {
  size_t n = 0u;

  for (size_t i = 0u; code[i] != '\0'; ++i) {
    if (i > 0u && i % GROUP == 0u) {
      out[n++] = '-';
    }

    out[n++] = code[i];
  }

  out[n] = '\0';
}
