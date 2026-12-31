/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_rank - which sources deserve a connection, by how fast they gave blocks
 *
 * DESCRIPTION
 *      A download talks to a limited number of sources at once. While there is
 *      room everyone gets a connection. Once every place is taken and others
 *      wait, the slowest leave for sources that nobody has tried yet, or for
 *      those that were more than twice as fast. A speed is forgotten after a
 *      while, so a source that was slow gets another chance. One that failed
 *      and has no speed gets a place only when one is free, and few places are
 *      ever held by sources that gave nothing yet, so addresses where nobody
 *      answers do not crowd out sources that are slow but work.
 *
 *      Nothing here is locked. The object that owns the sources guards them.
 */
#ifndef PUDN_SDK_RANK_H
#define PUDN_SDK_RANK_H

#include <stddef.h>
#include <stdint.h>

#define SDK_RANK_LOOK_MS 2000u      /* A source is watched for so long before it is judged */
#define SDK_RANK_LOOK_MOST_MS 10000u /* Or for so long, when its blocks are large or rare */
#define SDK_RANK_KEPT_MS 60000u     /* How long a speed is remembered */
#define SDK_RANK_STAYS_MS 10000u    /* A source that is needed is not asked to leave again within this time */
#define SDK_RANK_SWAPS 4u           /* So many places at most are being given up or were given to sources that gave nothing yet */

typedef struct {
  int seated;                       /* It has a connection, or is getting one */
  int leaves;                       /* It was asked to make room */
  uint32_t blocks;                  /* Given since the last judgement */
  uint64_t bytes;
  uint64_t seated_at;
  uint64_t since;                   /* The last judgement, or when it was seated */
  uint64_t judged_at;               /* 0 for never */
  uint64_t speed;                   /* Bytes per second at the last judgement */
  uint64_t stays_until;
} sdk_rank;

/* One source as the ranking sees it */
typedef struct {
  sdk_rank *rank;
  int waits;                        /* It could be given a place now */
  int failed;                       /* The last attempt to reach it did not work */
} sdk_candidate;

void sdk_rank_seat(sdk_rank *r, uint64_t now);
void sdk_rank_gave(sdk_rank *r, size_t bytes);
void sdk_rank_leave(sdk_rank *r, uint64_t now);

/* The one that waits and deserves a place most, the first of equals, or count when none waits */
uint32_t sdk_rank_next(const sdk_candidate *all, uint32_t count, uint64_t now);

/* Judges those that are seated and, once all places are taken, asks the slowest to leave. Returns how many it asked. */
uint32_t sdk_rank_swap(const sdk_candidate *all, uint32_t count, uint32_t places, uint64_t now);

/* It alone has something that is missing, so it stays after all */
void sdk_rank_stay(sdk_rank *r, uint64_t now);

#endif
