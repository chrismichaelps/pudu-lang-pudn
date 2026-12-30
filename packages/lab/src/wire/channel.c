/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Channels: where those who know the key of one meet, and what they show each
 * other there. The signature of a notice is not checked here.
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

static uint64_t number_at(const uint8_t *data) {
  uint64_t value = 0u;

  for (size_t i = 0u; i < 8u; ++i) {
    value = value << 8 | data[i];
  }

  return value;
}

int notice_look(const uint8_t *data, size_t len, wire_notice *out) {
  if (len < NOTICE_LEAST || len > NOTICE_MOST) {
    return -1;
  }

  out->kind = data[0];
  out->number = number_at(data + NOTICE_NUMBER);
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

  /* A new mark each time, or the other side would take us for itself */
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
