/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Both lines hold a reference to each object in them. Objects are started, and
 * references given back, only after the lock of the queue is released.
 */
#include <string.h>
#include "engine.h"

void sdk_queue_open(sdk_queue *q) {
  memset(q, 0, sizeof(*q));
  (void)pthread_mutex_init(&q->lock, NULL);
  q->most = SDK_QUEUE_USUAL;
  q->patience_ms = SDK_QUEUE_PATIENCE_MS;
}

void sdk_queue_close(sdk_queue *q) { pthread_mutex_destroy(&q->lock); }

static int is_behind(const sdk_object *a, const sdk_object *b) {
  return a->turn.round != b->turn.round ? a->turn.round > b->turn.round : a->turn.turn > b->turn.turn;
}

static void take_out(sdk_queue *q, sdk_object *o) {
  sdk_line *line = &q->lines[o->turn.side];

  *(o->turn.prev != NULL ? &o->turn.prev->turn.next : &line->first) = o->turn.next;
  *(o->turn.next != NULL ? &o->turn.next->turn.prev : &line->last) = o->turn.prev;
  o->turn.next = NULL;
  o->turn.prev = NULL;
  o->turn.side = QUEUE_OUT;
  line->count--;
}

/* The search begins at the end, which is where a new one belongs most often */
static void put_in(sdk_queue *q, sdk_object *o, sdk_queue_side side) {
  sdk_line *line = &q->lines[side];
  sdk_object *before = line->last;

  while (before != NULL && is_behind(before, o)) {
    before = before->turn.prev;
  }

  o->turn.prev = before;
  o->turn.next = before != NULL ? before->turn.next : line->first;
  *(before != NULL ? &before->turn.next : &line->first) = o;
  *(o->turn.next != NULL ? &o->turn.next->turn.prev : &line->last) = o;
  o->turn.side = side;
  line->count++;
}

static void let_run(sdk_queue *q, sdk_object *o) {
  take_out(q, o);
  o->turn.since = sdk_now_ms();
  o->turn.bytes = 0u;
  put_in(q, o, QUEUE_RUNS);
}

/* The next one to start, with a reference for the caller, or NULL */
static sdk_object *call_next(sdk_queue *q) {
  pthread_mutex_lock(&q->lock);

  sdk_object *o = q->lines[QUEUE_RUNS].count < q->most ? q->lines[QUEUE_WAITS].first : NULL;

  o = o != NULL && atomic_load(&o->session->stopping) ? NULL : o;

  if (o != NULL) {
    let_run(q, o);
    sdk_object_retain(o);
  }

  pthread_mutex_unlock(&q->lock);

  return o;
}

static void fill_places(pudn_session *s, const sdk_object *caller) {
  for (sdk_object *o = call_next(&s->queue); o != NULL; o = call_next(&s->queue)) {
    if (o != caller) {
      sdk_transfer_start(o);
    }

    sdk_object_release(o);
  }
}

void sdk_queue_join(sdk_object *o) {
  sdk_queue *q = &o->session->queue;

  pthread_mutex_lock(&q->lock);
  o->turn.turn = ++q->highest;
  pthread_mutex_unlock(&q->lock);
}

void sdk_queue_restore(sdk_object *o, int64_t turn) {
  sdk_queue *q = &o->session->queue;

  pthread_mutex_lock(&q->lock);
  o->turn.turn = turn;
  q->lowest = turn < q->lowest ? turn : q->lowest;
  q->highest = turn > q->highest ? turn : q->highest;
  pthread_mutex_unlock(&q->lock);
}

int sdk_queue_enter(sdk_object *o) {
  sdk_queue *q = &o->session->queue;

  sdk_object_retain(o); /* For the line */
  pthread_mutex_lock(&q->lock);

  int joins = o->turn.side == QUEUE_OUT;

  if (joins) {
    put_in(q, o, QUEUE_WAITS);
  }

  if (o->turn.hurried && o->turn.side == QUEUE_WAITS) {
    let_run(q, o);
  }

  pthread_mutex_unlock(&q->lock);

  if (!joins) {
    sdk_object_release(o);
  }

  fill_places(o->session, o);
  pthread_mutex_lock(&q->lock);

  int runs = o->turn.side == QUEUE_RUNS;

  pthread_mutex_unlock(&q->lock);

  return runs;
}

void sdk_queue_leave(sdk_object *o) {
  pudn_session *s = o->session;
  sdk_queue *q = &s->queue;

  pthread_mutex_lock(&q->lock);

  int leaves = o->turn.side != QUEUE_OUT;

  if (leaves) {
    take_out(q, o);
  }

  o->turn.hurried = 0;
  pthread_mutex_unlock(&q->lock);

  if (leaves) {
    fill_places(s, NULL);
    sdk_object_release(o);
  }
}

void sdk_queue_hurry(sdk_object *o) {
  sdk_queue *q = &o->session->queue;

  pthread_mutex_lock(&q->lock);

  int starts = o->turn.side == QUEUE_WAITS;

  o->turn.hurried = 1;

  if (starts) {
    let_run(q, o);
  }

  pthread_mutex_unlock(&q->lock);

  if (starts) {
    sdk_transfer_start(o);
  }
}

static void move_first(sdk_queue *q, sdk_object *o) {
  o->turn.turn = --q->lowest;
  o->turn.round = 0u;
}

static void move_last(sdk_queue *q, sdk_object *o) {
  const sdk_object *last = q->lines[QUEUE_WAITS].last;

  o->turn.turn = ++q->highest;
  o->turn.round = last != NULL ? last->turn.round : 0u;
}

static void trade(sdk_object *a, sdk_object *b) {
  int64_t turn = a->turn.turn;
  uint32_t round = a->turn.round;

  a->turn.turn = b->turn.turn;
  a->turn.round = b->turn.round;
  b->turn.turn = turn;
  b->turn.round = round;
}

/* Only one that waits has somebody before or behind it */
static void move_earlier(sdk_queue *q, sdk_object *o) {
  sdk_object *other = o->turn.side == QUEUE_WAITS ? o->turn.prev : NULL;

  (void)q;

  if (other != NULL) {
    trade(o, other);
  }
}

static void move_later(sdk_queue *q, sdk_object *o) {
  sdk_object *other = o->turn.side == QUEUE_WAITS ? o->turn.next : NULL;

  (void)q;

  if (other != NULL) {
    trade(o, other);
  }
}

void sdk_queue_move(sdk_object *o, sdk_queue_place place) {
  static void (*const MOVES[])(sdk_queue *q, sdk_object *o) = {
    [QUEUE_FIRST] = move_first, [QUEUE_EARLIER] = move_earlier, [QUEUE_LATER] = move_later, [QUEUE_LAST] = move_last
  };
  sdk_queue *q = &o->session->queue;

  pthread_mutex_lock(&q->lock);

  int side = o->turn.side;

  MOVES[place](q, o);

  if (side != QUEUE_OUT) {
    take_out(q, o);
    put_in(q, o, (sdk_queue_side)side);
  }

  pthread_mutex_unlock(&q->lock);
}

/* Its runner stops, gives the place back, and stands in line again */
static int ask_to_yield(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int asks = !o->yields;

  o->yields = 1;
  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);

  return asks;
}

void sdk_queue_limit(pudn_session *s, uint32_t most, uint64_t patience_ms) {
  sdk_queue *q = &s->queue;

  pthread_mutex_lock(&q->lock);
  q->most = most == 0u ? SDK_QUEUE_USUAL : most < SDK_QUEUE_MOST ? most : SDK_QUEUE_MOST;
  q->patience_ms = patience_ms > 0u ? patience_ms : SDK_QUEUE_PATIENCE_MS;

  uint32_t runs = q->lines[QUEUE_RUNS].count;

  for (sdk_object *o = q->lines[QUEUE_RUNS].last; o != NULL && runs > q->most; o = o->turn.prev) {
    if (!o->turn.hurried) {
      (void)ask_to_yield(o);
      --runs;
    }
  }

  pthread_mutex_unlock(&q->lock);
  fill_places(s, NULL);
}

/* Whether a running download received nothing since it was last looked at */
static int is_idle(sdk_object *o, uint64_t now) {
  pthread_mutex_lock(&o->lock);

  int searching = o->state == PUDN_STATE_RESOLVING || o->state == PUDN_STATE_DOWNLOADING;
  int read = o->cursor_at != 0u && now - o->cursor_at < SDK_INTEREST_MS;
  uint64_t bytes = o->downloaded;

  pthread_mutex_unlock(&o->lock);

  int idle = searching && !read && bytes == o->turn.bytes;

  o->turn.bytes = bytes;

  return idle;
}

void sdk_queue_tick(pudn_session *s, uint64_t now) {
  sdk_queue *q = &s->queue;

  pthread_mutex_lock(&q->lock);

  uint32_t waiting = q->lines[QUEUE_WAITS].count;

  for (sdk_object *o = q->lines[QUEUE_RUNS].first; o != NULL; o = o->turn.next) {
    if (!is_idle(o, now)) {
      o->turn.since = now;
      o->turn.round = 0u;
    } else if (waiting > 0u && !o->turn.hurried && now - o->turn.since >= q->patience_ms && ask_to_yield(o)) {
      o->turn.round = q->lines[QUEUE_WAITS].last->turn.round + 1u;
      --waiting;
    }
  }

  pthread_mutex_unlock(&q->lock);
}
