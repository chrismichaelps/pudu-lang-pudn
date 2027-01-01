/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Channels: where those who know the key of one meet, and what they show each
 * other there. A notice is taken only when its layout, its rules, and its
 * signature fit.
 */
#include <string.h>

#include "digest.h"
#include "wire.h"

#define MARK "channel/v1/"

int channel_place(const char *link, char out[65]) {
  const char *key = strstr(link, MARK);
  char whole[96];

  if (key == NULL || strspn(key + strlen(MARK), "0123456789abcdef") != 64u) {
    return -1;
  }

  (void)lab_format(whole, sizeof(whole), "PUDN-CHANNEL-V1|%.64s", key + strlen(MARK));
  sha256_hex(whole, strlen(whole), out);

  return 0;
}

#define NOTICE_FIXED 133u
#define NOTICE_MOST_NUMBER ((1ull << 53) - 1u)
#define NOTICE_LONGEST_S (366u * 24u * 60u * 60u)
#define NOTICE_MOST_NAME 255u
#define NOTICE_MOST_LABEL 64u

static uint64_t number_at(const uint8_t *data, size_t bytes) {
  uint64_t value = 0u;

  for (size_t i = 0u; i < bytes; ++i) {
    value = value << 8 | data[i];
  }

  return value;
}

static int any_byte(const uint8_t *data, size_t len) {
  uint8_t any = 0u;

  for (size_t i = 0u; i < len; ++i) {
    any |= data[i];
  }

  return any != 0u;
}

static int words_fit(const uint8_t *text, size_t len) {
  size_t at = 0u;

  while (at < len) {
    uint8_t c = text[at];
    size_t need = c < 0x80u ? 1u : (c >= 0xc2u && c < 0xe0u) ? 2u : (c & 0xf0u) == 0xe0u ? 3u : (c >= 0xf0u && c < 0xf5u) ? 4u : 0u;

    if (c == 0u || need == 0u || need > len - at) {
      return 0;
    }

    for (size_t i = 1u; i < need; ++i) {
      if ((text[at + i] & 0xc0u) != 0x80u) {
        return 0;
      }
    }

    if ((c == 0xe0u && text[at + 1u] < 0xa0u) || (c == 0xedu && text[at + 1u] > 0x9fu) || (c == 0xf0u && text[at + 1u] < 0x90u) ||
        (c == 0xf4u && text[at + 1u] > 0x8fu)) {
      return 0;
    }

    at += need;
  }

  return 1;
}

static int take_words(const uint8_t *data, size_t body, size_t *at, size_t most, size_t *len) {
  if (*at >= body) {
    return 0;
  }

  *len = data[(*at)++];

  if (*len > most || *len > body - *at) {
    return 0;
  }

  if (!words_fit(data + *at, *len)) {
    return 0;
  }

  *at += *len;

  return 1;
}

static int notice_fits(const uint8_t *data, size_t len) {
  size_t name_len = 0u;
  size_t label_len = 0u;
  size_t body;
  size_t at = NOTICE_FIXED;
  uint8_t kind;
  uint64_t number;
  uint64_t issued;
  uint64_t expires;
  uint64_t bytes;
  uint32_t files;
  int names_object;
  int describes;

  if (len < NOTICE_LEAST || len > NOTICE_MOST) {
    return 0;
  }

  body = len - 64u;
  kind = data[0];
  number = number_at(data + NOTICE_NUMBER, 8u);
  issued = number_at(data + 41u, 8u);
  expires = number_at(data + 49u, 8u);
  bytes = number_at(data + 121u, 8u);
  files = (uint32_t)number_at(data + 129u, 4u);
  names_object = any_byte(data + NOTICE_ROOT, 32u);
  describes = kind == NOTICE_IS_CURRENT;

  if ((kind != NOTICE_IS_CURRENT && kind != NOTICE_IS_WITHDRAWN && kind != NOTICE_IS_ENDED) || !any_byte(data + 1u, 32u) || number == 0u ||
      number > NOTICE_MOST_NUMBER || issued > NOTICE_MOST_NUMBER || expires > NOTICE_MOST_NUMBER || bytes > NOTICE_MOST_NUMBER) {
    return 0;
  }

  if (!take_words(data, body, &at, NOTICE_MOST_NAME, &name_len) || !take_words(data, body, &at, NOTICE_MOST_LABEL, &label_len) || at != body) {
    return 0;
  }

  if (kind == NOTICE_IS_ENDED ? names_object : !names_object) {
    return 0;
  }

  if (!describes) {
    return expires == 0u && !any_byte(data + NOTICE_META, 32u) && bytes == 0u && files == 0u && name_len == 0u;
  }

  return expires > issued && expires - issued <= NOTICE_LONGEST_S && files > 0u && name_len > 0u;
}

int notice_look(const uint8_t *data, size_t len, wire_notice *out) {
  uint8_t text[15u + NOTICE_MOST];
  size_t body;

  if (!notice_fits(data, len)) {
    return -1;
  }

  body = len - 64u;
  memcpy(text, "PUDN-NOTICE-V1|", 15u);
  memcpy(text + 15u, data, body);

  if (ed25519_verify(data + body, text, 15u + body, data + 1) != 0) {
    return -1;
  }

  out->kind = data[0];
  out->number = number_at(data + NOTICE_NUMBER, 8u);
  lab_hex(data + NOTICE_ROOT, 32u, out->root);
  lab_hex(data + NOTICE_META, 32u, out->meta);

  return 0;
}

int channel_show(wire_session *session, lab_random *random, const uint8_t *notice, size_t len, lab_text *out, uint64_t deadline) {
  uint8_t frame[NOTICE_MARK + 2u * NOTICE_MOST];
  int kind = -1;

  if (len > sizeof(frame) - NOTICE_MARK) {
    return -1;
  }

  /* A new mark for each connection */
  lab_random_fill(random, frame, NOTICE_MARK);

  if (len > 0u) {
    memcpy(frame + NOTICE_MARK, notice, len);
  }

  out->len = 0u;

  if (session_send(session, KIND_NOTE, frame, NOTICE_MARK + len, deadline) == 0) {
    kind = session_receive(session, out, deadline);
  }

  if (kind != KIND_NOTE || out->len < NOTICE_MARK) {
    out->len = 0u;

    return -1;
  }

  out->len -= NOTICE_MARK;
  memmove(out->data, out->data + NOTICE_MARK, out->len);

  return 0;
}
