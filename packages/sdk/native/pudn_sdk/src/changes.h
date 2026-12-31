/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_changes - which objects are different since somebody last asked
 *
 * DESCRIPTION
 *      A program that shows many objects asks often and finds few of them
 *      different. Each difference gets the next number, so whoever remembers
 *      the number of the last one it saw is told only what came after. Any
 *      number of programs may ask, each with a number of its own.
 */
#ifndef PUDN_SDK_CHANGES_H
#define PUDN_SDK_CHANGES_H

#include <pthread.h>
#include <stdint.h>
#include "pudn_sdk.h"

#define SDK_CHANGES_GONE 256u       /* Removed objects that are remembered */

typedef struct {
  char id[PUDN_SDK_ID_BYTES];
  uint64_t at;
} sdk_gone;

typedef struct {
  pthread_mutex_t lock;
  char epoch[PUDN_SDK_TOKEN_BYTES]; /* Numbers of one session mean nothing to another */
  uint64_t at;                      /* The last number given */
  uint64_t forgot;                  /* The number of the last removal that is not remembered */
  sdk_gone gone[SDK_CHANGES_GONE];  /* The oldest is overwritten first */
  uint64_t gone_count;
} sdk_changes;

int32_t sdk_changes_open(sdk_changes *c);
void sdk_changes_close(sdk_changes *c);
void sdk_changes_remove(sdk_changes *c, const char *id);

#endif
