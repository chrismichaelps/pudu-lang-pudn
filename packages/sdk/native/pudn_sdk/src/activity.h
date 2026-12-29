/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What a session did lately, block by block, for the developer tools to show.
 * It stays in memory, names no file on this computer, and is told to nobody
 * but the program that holds the session.
 */
#ifndef PUDN_SDK_ACTIVITY_H
#define PUDN_SDK_ACTIVITY_H

#include <stdint.h>

struct sdk_object;

typedef enum {
  ACTIVITY_BEGIN = 0,
  ACTIVITY_SOURCE,
  ACTIVITY_READY,
  ACTIVITY_STATE,
  ACTIVITY_CLOSE,
  ACTIVITY_DIAL,
  ACTIVITY_CONNECT,
  ACTIVITY_LOST,
  ACTIVITY_REST,
  ACTIVITY_ASK,
  ACTIVITY_ANSWER,
  ACTIVITY_UNANSWERED,
  ACTIVITY_DROPPED,
  ACTIVITY_WAIT,
  ACTIVITY_CALLER,
  ACTIVITY_SENT,
  ACTIVITY_LEFT,
  ACTIVITY_KINDS
} activity_kind;

typedef enum { ANSWER_KEPT = 0, ANSWER_SPARE, ANSWER_FORGED } answer_result;

/* One report; each kind uses only some of the numbers */
typedef struct {
  uint32_t party;                   /* A source or a caller, counted from 1 */
  uint32_t index;                   /* The block, or for CONNECT how many it has */
  uint32_t size;                    /* Bytes, or for ASK how many requests may be open */
  uint32_t spent;                   /* Microseconds of checking or waiting */
  int32_t code;                     /* An answer_result, or why a source was lost */
} activity_facts;

typedef struct sdk_activity sdk_activity;

sdk_activity *sdk_activity_open(void);
void sdk_activity_free(sdk_activity *a);
uint64_t sdk_activity_clock(void);

/* Take no lock before this one: it is held while objects are looked at */
void sdk_activity_begin(struct sdk_object *o);
void sdk_activity_note(struct sdk_object *o, activity_kind kind, activity_facts facts);

#endif /* PUDN_SDK_ACTIVITY_H */
