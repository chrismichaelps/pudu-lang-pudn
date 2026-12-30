/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_mirror - tells a connection that leads back to its own session
 *
 * DESCRIPTION
 *      A session that waits at a relay may be the one the relay calls when the
 *      same session asks for an object. Both ends of a connection hold the same
 *      key, so each end leaves a digest of it here, and the second to come finds
 *      that of the first. Only the latest connections are remembered.
 */
#ifndef PUDN_SDK_MIRROR_H
#define PUDN_SDK_MIRROR_H

#include <pthread.h>
#include <stdint.h>

#define SDK_MIRROR_SLOTS 64u

typedef struct {
  char digest[65];                  /* Empty while unused */
  int met;                          /* Both ends were here */
} sdk_mirror_slot;

typedef struct {
  pthread_mutex_t lock;
  sdk_mirror_slot slots[SDK_MIRROR_SLOTS];
  uint32_t next;
} sdk_mirror;

void sdk_mirror_open(sdk_mirror *m);
void sdk_mirror_close(sdk_mirror *m);

/* Leaves one end. Returns 1 when the other end is here as well. */
int sdk_mirror_meet(sdk_mirror *m, const uint8_t key[32]);

/* Whether both ends were here by now */
int sdk_mirror_met(sdk_mirror *m, const uint8_t key[32]);

#endif /* PUDN_SDK_MIRROR_H */
