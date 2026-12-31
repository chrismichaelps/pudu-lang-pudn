/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The connections of a session by the digest of a key that both ends hold.
 */
#include <string.h>
#include "mirror.h"
#include "pudn_player.h"

static int digest_of(const uint8_t key[32], char out[65]) {
  static const char LABEL[] = "PUDN-MIRROR-V1";
  uint8_t text[sizeof(LABEL) + 32u];

  memcpy(text, LABEL, sizeof(LABEL));
  memcpy(text + sizeof(LABEL), key, 32u);

  return pudn_secure_sha256_hex(text, sizeof(text), out) == PUDN_PLAYER_OK;
}

static sdk_mirror_slot *find_slot(sdk_mirror *m, const char *digest) {
  for (uint32_t i = 0u; i < SDK_MIRROR_SLOTS; ++i) {
    if (strcmp(m->slots[i].digest, digest) == 0) {
      return &m->slots[i];
    }
  }

  return NULL;
}

void sdk_mirror_open(sdk_mirror *m) {
  memset(m, 0, sizeof(*m));
  pthread_mutex_init(&m->lock, NULL);
}

void sdk_mirror_close(sdk_mirror *m) { pthread_mutex_destroy(&m->lock); }

int sdk_mirror_meet(sdk_mirror *m, const uint8_t key[32]) {
  char digest[65];

  if (!digest_of(key, digest)) {
    return 0;
  }

  pthread_mutex_lock(&m->lock);

  sdk_mirror_slot *slot = find_slot(m, digest);
  int met = slot != NULL;

  if (met) {
    slot->met = 1;
  } else {
    slot = &m->slots[m->next++ % SDK_MIRROR_SLOTS];
    memcpy(slot->digest, digest, sizeof(digest));
    slot->met = 0;
  }

  pthread_mutex_unlock(&m->lock);

  return met;
}

int sdk_mirror_met(sdk_mirror *m, const uint8_t key[32]) {
  char digest[65];

  if (!digest_of(key, digest)) {
    return 0;
  }

  pthread_mutex_lock(&m->lock);

  const sdk_mirror_slot *slot = find_slot(m, digest);
  int met = slot != NULL && slot->met;

  pthread_mutex_unlock(&m->lock);

  return met;
}
