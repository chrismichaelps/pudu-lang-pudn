/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_queue - whose turn it is to download
 *
 * DESCRIPTION
 *      A few downloads run at once and the others wait in line, in the order of
 *      their turns. One that waits has no thread. When a place is free the first
 *      in line gets it and is started. A download that received nothing for a
 *      while gives its place to one that waits and goes behind all of them, so
 *      objects that nobody shares now do not hold up the rest. One that is
 *      hurried runs beside the others, however many there are.
 *
 *      The queue has its own lock, which comes before the lock of the session
 *      and before that of an object.
 */
#ifndef PUDN_SDK_QUEUE_H
#define PUDN_SDK_QUEUE_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>

#define SDK_QUEUE_USUAL 24u         /* Downloads at once when nobody chose a number */
#define SDK_QUEUE_MOST 64u
#define SDK_QUEUE_PATIENCE_MS 60000u /* For how long one may receive nothing while others wait */

struct sdk_object;
struct pudn_session;

typedef enum { QUEUE_WAITS = 0, QUEUE_RUNS = 1, QUEUE_OUT = 2 } sdk_queue_side;
typedef enum { QUEUE_FIRST = 0, QUEUE_EARLIER = 1, QUEUE_LATER = 2, QUEUE_LAST = 3 } sdk_queue_place;

/* The part of an object that the queue keeps */
typedef struct {
  struct sdk_object *next;
  struct sdk_object *prev;
  _Atomic int side;                 /* A sdk_queue_side */
  _Atomic int64_t turn;             /* The lowest is first */
  uint32_t round;                   /* How often it gave its place away since it last received something */
  int hurried;
  uint64_t bytes;                   /* Received when last looked at, and since when it is so */
  uint64_t since;
} sdk_turn;

typedef struct {
  struct sdk_object *first;
  struct sdk_object *last;
  uint32_t count;
} sdk_line;

typedef struct {
  pthread_mutex_t lock;
  sdk_line lines[2];                /* Those that wait, in order, and those that run */
  uint32_t most;
  uint64_t patience_ms;
  int64_t lowest;
  int64_t highest;
} sdk_queue;

void sdk_queue_open(sdk_queue *q);
void sdk_queue_close(sdk_queue *q);

/* Gives an object the last turn, or the one that it had in an earlier session */
void sdk_queue_join(struct sdk_object *o);
void sdk_queue_restore(struct sdk_object *o, int64_t turn);

/* Whether the object may download now. If not it is in line, and is started when its turn comes. */
int sdk_queue_enter(struct sdk_object *o);
/* Gives up a place, or stops waiting. It does nothing for one that has neither. */
void sdk_queue_leave(struct sdk_object *o);
/* From now on until it leaves, the object does not wait */
void sdk_queue_hurry(struct sdk_object *o);
void sdk_queue_move(struct sdk_object *o, sdk_queue_place place);

/* 0 is the usual for either */
void sdk_queue_limit(struct pudn_session *s, uint32_t most, uint64_t patience_ms);
void sdk_queue_tick(struct pudn_session *s, uint64_t now);

#endif
