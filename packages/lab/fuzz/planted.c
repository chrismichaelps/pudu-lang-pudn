/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Bugs on purpose. The laboratory proves on them that it finds, tells apart,
 * and shortens what breaks a program. Never link this with anything else.
 */
#include <stdlib.h>
#include <string.h>

#include "harness.h"

static volatile int g_sink = 0;

/* Each condition lies behind the one before, so only a search that notices progress gets there */
static void deep(const uint8_t *data, size_t len) {
  if (len > 3u && data[0] == 'P') {
    g_sink = 1;

    if (data[1] == 'U') {
      g_sink = 2;

      if (data[2] == 'D') {
        g_sink = 3;

        if (data[3] == 'N') {
          abort();
        }
      }
    }
  }
}

static void overrun(const uint8_t *data, size_t len) {
  uint8_t *room = (uint8_t *)malloc(8u);

  if (room != NULL) {
    memset(room, 0, 8u);

    if (len > 2u && data[0] == '{') {
      room[data[1] % 16u] = data[2];
    }

    g_sink = room[0];
    free(room);
  }
}

static void endless(const uint8_t *data, size_t len) {
  while (len > 0u && data[0] == '!') {
    g_sink = g_sink + 1 > 1000 ? 0 : g_sink + 1;
  }
}

static void sound(const uint8_t *data, size_t len) { g_sink = len > 0u ? data[len - 1u] : 0; }

const fuzz_target FUZZ_TARGETS[] = { { "deep", deep }, { "endless", endless }, { "overrun", overrun }, { "sound", sound }, { NULL, NULL } };
