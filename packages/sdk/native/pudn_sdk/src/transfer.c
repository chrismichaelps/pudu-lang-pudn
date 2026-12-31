/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Moves an object toward completion. One runner thread per busy object walks it
 * through hashing, or through resolving, downloading, and verifying; a worker
 * thread per source fetches blocks.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "engine.h"

#define WINDOW_FIRST 4u             /* Requests in flight per peer, and how far that may grow */
#define WINDOW_FIRST_BYTES (256u * 1024u)
#define WINDOW_MOST 256u
#define WINDOW_MOST_BYTES (32u * 1024u * 1024u)
#define WEB_RUN_BYTES (4u * 1024u * 1024u) /* Neighbouring blocks asked for at once */
#define WEB_CHUNK_BYTES 65536u
#define WEB_SILENT_MS 4000u         /* A web server that sends nothing for so long is asked again on a new line */
#define WEB_MOST_SILENCES 3u        /* Each one doubles the wait, for servers that are only slow */
#define WEB_SKIP_BYTES (256u * 1024u) /* A reader further ahead than this is not made to wait for what lies between */
#define WORKER_IDLE_MS 10000u       /* Leave a peer that has nothing for us */
#define WORKER_MAP_MS 1000u
#define MAP_AGAIN_MS 3000u          /* How often a busy peer that lacks blocks is asked what it has by now */
#define MAP_QUESTION UINT32_MAX     /* In the place of a block, in the list of open requests */
#define WORKER_MIN_FRAME_BYTES 16384u
#define DUPLICATE_AFTER_MS 2000u    /* Ask a second peer for a block a reader waits on */
#define STALE_MOST_MS 5000u         /* Ask a second peer once nothing else is left */
#define STALE_LEAST_MS 500u
#define STALE_TIMES 4u              /* Or sooner, when it answers this many times as fast */
#define RETRY_BASE_MS 1000u
#define RETRY_MAX_SHIFT 6u
#define RELAY_AGAIN_MS 250u         /* It calls somebody else the next time */
#define RELAY_LATELY_MS (10u * 60u * 1000u) /* A relay that gave blocks within this time is asked again soon */
#define RELAY_SOON_MS 2000u
#define VERIFY_ROUNDS 3
#define STEP_MS 100
#define RANK_EVERY_MS 1000u         /* How often the sources of a full download are compared */
#define GREETING_BYTES 65536u       /* Answers to a greeting, for how long to wait */

typedef struct {
  sdk_object *object;
  uint32_t slot;
} worker_job;

/*
 * How many requests one peer may have open. A line stays full while it holds
 * twice what it carries in the time one answer takes, and a longer queue only
 * delays what a reader asks for next, so the window follows both measures.
 */
typedef struct {
  uint32_t open;
  uint32_t size;
  uint32_t least;
  uint32_t most;
  uint32_t answers;
  size_t block_bytes;
  uint64_t bytes;
  uint64_t since;
  uint64_t best;                    /* Bytes per second, slowly forgotten */
  uint64_t delay;                   /* Shortest wait for an answer, in milliseconds */
  uint32_t blocks[WINDOW_MOST];     /* Oldest first, the order they are answered in */
  uint64_t asked_at[WINDOW_MOST];
} pull_window;

/* What a worker needs to fetch from one source */
typedef struct {
  sdk_object *object;
  const sdk_peer *peer;
  uint32_t slot;                    /* Its place among the sources, the same as long as it is active */
  uint8_t *data;
  size_t cap;
  uint8_t *map;
  uint8_t *counted;                 /* The blocks this source is counted as a holder of */
  uint32_t seed;
} pull_job;

static uint32_t window_clamp(uint64_t size, uint32_t least, uint32_t most) {
  return size < least ? least : size > most ? most : (uint32_t)size;
}

static void window_open(pull_window *w, size_t block_bytes) {
  memset(w, 0, sizeof(*w));
  w->block_bytes = block_bytes > 0u ? block_bytes : 1u;
  w->most = window_clamp(WINDOW_MOST_BYTES / w->block_bytes, WINDOW_FIRST, WINDOW_MOST);
  w->least = window_clamp(WINDOW_FIRST_BYTES / w->block_bytes, WINDOW_FIRST, w->most);
  w->size = w->least;
  w->since = sdk_now_ms();
  w->delay = UINT64_MAX;
}

static void window_ask(pull_window *w, uint32_t block) {
  w->blocks[w->open] = block;
  w->asked_at[w->open++] = sdk_now_ms();
}

/* Take the oldest request out, now that it is answered */
static uint32_t window_answered(pull_window *w, size_t bytes) {
  uint32_t block = w->blocks[0];
  uint64_t now = sdk_now_ms();
  uint64_t waited = now > w->asked_at[0] ? now - w->asked_at[0] : 1u;

  w->open--;
  memmove(w->blocks, w->blocks + 1, w->open * sizeof(w->blocks[0]));
  memmove(w->asked_at, w->asked_at + 1, w->open * sizeof(w->asked_at[0]));

  if (bytes == 0u) {
    return block;
  }

  w->delay = waited < w->delay ? waited : w->delay;
  w->bytes += bytes;

  if (++w->answers >= w->size) {
    uint64_t speed = w->bytes * 1000u / (now > w->since ? now - w->since : 1u);

    w->best -= w->best / 8u;
    w->best = speed > w->best ? speed : w->best;
    w->size = window_clamp(w->best * w->delay / 500u / w->block_bytes, w->least, w->most);
    w->bytes = 0u;
    w->answers = 0u;
    w->since = now;
  }

  return block;
}

static void nap(sdk_object *o, int ms) {
  struct timespec until;

  clock_gettime(CLOCK_REALTIME, &until);
  until.tv_nsec += (long)ms * 1000000L;
  until.tv_sec += until.tv_nsec / 1000000000L;
  until.tv_nsec %= 1000000000L;
  pthread_mutex_lock(&o->lock);
  (void)pthread_cond_timedwait(&o->changed, &o->lock, &until);
  pthread_mutex_unlock(&o->lock);
}

static int next_random(uint32_t *seed) {
  *seed = *seed * 1103515245u + 12345u;

  return (int)(*seed >> 1);
}

static int is_wanted(const sdk_object *o, const uint8_t *map, uint32_t b) {
  return !o->have[b] && map[b];
}

/* How long another peer may keep a block before this one asks for it too */
static uint64_t patience(const pull_window *w) {
  if (w->delay >= STALE_MOST_MS / STALE_TIMES) {
    return STALE_MOST_MS;
  }

  return w->delay * STALE_TIMES > STALE_LEAST_MS ? w->delay * STALE_TIMES : STALE_LEAST_MS;
}

static int is_ours(const pull_window *w, uint32_t block) {
  for (uint32_t i = 0u; i < w->open; ++i) {
    if (w->blocks[i] == block) {
      return 1;
    }
  }

  return 0;
}

/*
 * NAME
 *      pick_block - choose the next block to request from one peer
 *
 * DESCRIPTION
 *      Blocks just ahead of a reader come first. The very one it waits for may
 *      be asked of a second peer when the first is slow, and so may those right
 *      behind it, all at once, if this peer is quick. Otherwise, or once the
 *      reader has enough ahead, the block that the fewest connected sources
 *      hold is next, so none is lost with the one source that has it, and peers
 *      downloading together get different blocks to trade. Once every block is
 *      asked for, the ones that are late are asked of a second peer, the oldest
 *      first, so a slow one cannot hold up the end.
 */
static int pick_block(sdk_object *o, const uint8_t *map, uint32_t *seed, const pull_window *w, uint32_t *out) {
  uint64_t now = sdk_now_ms();
  uint32_t total = o->desc->block_count;
  uint64_t late = patience(w);
  uint32_t random = (uint32_t)next_random(seed);
  int found = 0;

  pthread_mutex_lock(&o->lock);

  int reading = o->cursor_at != 0u && now - o->cursor_at < SDK_INTEREST_MS;
  uint32_t start = reading ? o->cursor : 0u;
  uint32_t ahead = reading ? sdk_object_read_ahead(o) : 0u;

  if (reading && is_wanted(o, map, o->cursor) && o->in_flight[o->cursor] == 1u && now - o->cursor_since > DUPLICATE_AFTER_MS && !is_ours(w, o->cursor)) {
    *out = o->cursor;
    found = 1;
  }

  uint32_t near = late <= DUPLICATE_AFTER_MS ? ahead : 0u;

  for (uint32_t b = start; !found && b < total && b - start < near; ++b) {
    if (is_wanted(o, map, b) && o->in_flight[b] == 1u && now - o->asked_at[b] > DUPLICATE_AFTER_MS && !is_ours(w, b)) {
      *out = b;
      found = 1;
    }
  }

  for (uint32_t b = start; !found && b < total && b - start < ahead; ++b) {
    if (is_wanted(o, map, b) && o->in_flight[b] == 0u) {
      *out = b;
      found = 1;
    }
  }

  found = found || sdk_choice_rarest(o->choice, map, random, out);

  uint32_t asked_count = 0u;
  const uint32_t *asked = sdk_choice_asked(o->choice, &asked_count);
  uint64_t oldest = now;

  for (uint32_t i = 0u, taken = found; !taken && i < asked_count; ++i) {
    uint32_t b = asked[i];

    if (map[b] && o->in_flight[b] == 1u && now - o->asked_at[b] > late && o->asked_at[b] < oldest && !is_ours(w, b)) {
      oldest = o->asked_at[b];
      *out = b;
      found = 1;
    }
  }

  if (found) {
    o->in_flight[*out]++;
    o->asked_at[*out] = now;
    sdk_object_sort(o, *out);
  }

  pthread_mutex_unlock(&o->lock);

  return found;
}

static void unpick(sdk_object *o, uint32_t block) {
  pthread_mutex_lock(&o->lock);
  o->in_flight[block]--;
  sdk_object_sort(o, block);
  pthread_mutex_unlock(&o->lock);
}

/* The source lacks a block after all */
static void forget_holder(const pull_job *job, uint32_t block) {
  pthread_mutex_lock(&job->object->lock);

  if (job->counted[block]) {
    sdk_choice_lose(job->object->choice, block);
  }

  pthread_mutex_unlock(&job->object->lock);
  job->counted[block] = 0u;
  job->map[block] = 0u;
}

/* Counts this source among the holders of what its map lists now, and no longer of what it listed before */
static void count_holder(const pull_job *job) {
  sdk_object *o = job->object;

  pthread_mutex_lock(&o->lock);

  for (uint32_t b = 0u; b < o->desc->block_count; ++b) {
    uint8_t holds = job->map[b] != 0u;

    if (holds != job->counted[b]) {
      (holds ? sdk_choice_gain : sdk_choice_lose)(o->choice, b);
      job->counted[b] = holds;
    }
  }

  pthread_mutex_unlock(&o->lock);
}

static int is_missing(sdk_object *o, uint32_t block) {
  pthread_mutex_lock(&o->lock);

  int missing = !o->have[block];

  pthread_mutex_unlock(&o->lock);

  return missing;
}

static int is_complete(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int complete = o->done_blocks == o->desc->block_count;

  pthread_mutex_unlock(&o->lock);

  return complete;
}

/* Nothing is left to receive, so a slow peer is not waited for */
static int32_t is_over(void *object) {
  sdk_object *o = (sdk_object *)object;

  return sdk_object_stopped(o) || is_complete(o);
}

/* No other connected source has what this one has, and it is missing. The object is locked. */
static int is_needed(const pull_job *job) {
  const sdk_object *o = job->object;

  for (uint32_t b = 0u; b < o->desc->block_count; ++b) {
    if (job->counted[b] && !o->have[b] && o->want[b] && sdk_choice_holders(o->choice, b) == 1u) {
      return 1;
    }
  }

  return 0;
}

/* The source was asked to make room for another, and can */
static int is_let_go(const pull_job *job) {
  sdk_object *o = job->object;

  pthread_mutex_lock(&o->lock);

  sdk_rank *rank = &o->peers[job->slot].rank;

  if (rank->leaves && is_needed(job)) {
    sdk_rank_stay(rank, sdk_now_ms());
  }

  int leaves = rank->leaves;

  pthread_mutex_unlock(&o->lock);

  return leaves;
}

/* Nothing more is to come from this source, now or at all */
static int32_t is_done_with(void *pull) {
  const pull_job *job = (const pull_job *)pull;

  return is_over(job->object) || is_let_go(job);
}

static void wait_at_most(const pull_job *job, uint32_t ms) {
  pudn_net_set_deadline(ms, is_done_with, (void *)(uintptr_t)job);
}

/* The source has nothing to give for a block it was asked for */
static void note_unanswered(const pull_job *job, uint32_t block) {
  sdk_activity_note(job->object, ACTIVITY_UNANSWERED, (activity_facts) { .party = job->peer->number, .index = block });
}

/* The source answers now, and this is what it holds */
static void note_connected(const pull_job *job) {
  uint32_t has = 0u;

  for (uint32_t i = 0u; i < job->object->desc->block_count; ++i) {
    has += job->map[i] != 0u;
  }

  count_holder(job);
  sdk_activity_note(job->object, ACTIVITY_CONNECT, (activity_facts) { .party = job->peer->number, .index = has });
}

/* Verify, store, and account for one answer; INTEGRITY means the peer lied */
static int32_t accept_block(const pull_job *job, uint32_t block, const uint8_t *data, size_t len) {
  sdk_object *o = job->object;
  char actual[65];
  activity_facts answer = { job->peer->number, block, (uint32_t)len, 0u, ANSWER_SPARE };
  uint64_t began = sdk_activity_clock();
  const pudn_descriptor *d = o->desc;

  if (len != (size_t)(d->offsets[block + 1u] - d->offsets[block]) ||
      pudn_secure_sha256_hex(data, len, actual) != PUDN_PLAYER_OK || memcmp(actual, d->digests[block], 64u) != 0) {
    answer.spent = (uint32_t)(sdk_activity_clock() - began);
    answer.code = ANSWER_FORGED;
    sdk_activity_note(o, ACTIVITY_ANSWER, answer);

    return PUDN_SDK_ERR_INTEGRITY;
  }

  answer.spent = (uint32_t)(sdk_activity_clock() - began);

  if (is_missing(o, block)) {
    if (sdk_storage_write(d, o->part, block, data) != PUDN_SDK_OK) {
      char text[160];

      snprintf(text, sizeof(text), "Could not write the download: %.100s", strerror(errno));
      sdk_object_set_state(o, PUDN_STATE_ERROR, text);
      note_unanswered(job, block);

      return PUDN_SDK_ERR_IO;
    }

    answer.code = sdk_object_mark(o, block, 1) ? ANSWER_KEPT : ANSWER_SPARE;
  }

  sdk_activity_note(o, ACTIVITY_ANSWER, answer);
  pthread_mutex_lock(&o->lock);
  o->downloaded += len;

  for (uint32_t i = 0u; i < o->peer_count; ++i) {
    if (o->peers[i].number == job->peer->number) {
      o->peers[i].gave_at = sdk_now_ms();
      o->peers[i].gave_bytes += len;
      sdk_rank_gave(&o->peers[i].rank, len);
      o->peers[i].failures = 0u; /* A bad line is no reason to wait longer for a source that delivers */
    }
  }

  pthread_mutex_unlock(&o->lock);

  return PUDN_SDK_OK;
}

/*
 * Keep a window of requests open until the peer has nothing left to give. The
 * first requests go out before its greeting is heard; what it lacks it answers
 * with nothing.
 */
static int32_t pull_blocks(const pull_job *job, pudn_secure_conn *conn, int heard) {
  sdk_object *o = job->object;
  uint32_t seed = job->seed;
  uint8_t *map = job->map;
  pull_window w;
  uint64_t useful_at = sdk_now_ms();
  uint64_t mapped_at = useful_at;
  int maps = 0;                     /* Questions for the map that are open */
  int32_t rc = PUDN_SDK_OK;

  window_open(&w, o->desc->max_block_bytes);

  while (rc == PUDN_SDK_OK && !sdk_object_stopped(o) && !is_let_go(job)) {
    uint32_t block = 0u;

    wait_at_most(job, pudn_net_wait_ms(job->cap));

    while (rc == PUDN_SDK_OK && w.open < w.size && pick_block(o, map, &seed, &w, &block)) {
      window_ask(&w, block);
      sdk_activity_note(o, ACTIVITY_ASK, (activity_facts) { .party = job->peer->number, .index = block, .size = w.size });

      if (pudn_secure_send_frame(conn, PUDN_WIRE_GETB, (const uint8_t *)o->desc->digests[block], 64u) != PUDN_PLAYER_OK) {
        rc = PUDN_SDK_ERR_NET;
      }
    }

    if (rc != PUDN_SDK_OK) {
      break;
    }

    if (!heard) {
      heard = 1;
      wait_at_most(job, pudn_net_wait_ms(GREETING_BYTES));
      rc = sdk_peer_hear(o, conn, job->peer->kind, map, o->desc->block_count);

      if (rc == PUDN_SDK_OK) {
        note_connected(job);
      }

      continue;
    }

    uint64_t now = sdk_now_ms();

    if (w.open == 0u) {
      if (now - useful_at > WORKER_IDLE_MS || (conn->caps_mask & PUDN_CAP_MAP) == 0u || is_complete(o)) {
        break;
      }

      nap(o, STEP_MS);

      if (now - mapped_at > WORKER_MAP_MS) {
        mapped_at = now;
        rc = sdk_peer_map(o, conn, map, o->desc->block_count);
        count_holder(job);
      }

      continue;
    }

    if (maps == 0 && w.open < WINDOW_MOST && now - mapped_at > MAP_AGAIN_MS && (conn->caps_mask & PUDN_CAP_MAP) != 0u && memchr(map, 0, o->desc->block_count) != NULL) {
      rc = sdk_peer_ask_map(o, conn);

      if (rc != PUDN_SDK_OK) {
        break;
      }

      window_ask(&w, MAP_QUESTION);
      maps = 1;
    }

    uint8_t kind = 0u;
    size_t got = 0u;
    int is_map = w.blocks[0] == MAP_QUESTION;

    if (pudn_secure_recv_frame(conn, &kind, job->data, job->cap, &got) != PUDN_PLAYER_OK || kind != (is_map ? PUDN_WIRE_MAP : PUDN_WIRE_BLOCK)) {
      rc = PUDN_SDK_ERR_NET;
      break;
    }

    block = window_answered(&w, is_map ? 0u : got);

    if (is_map) {
      sdk_peer_read_map(job->data, got, map, o->desc->block_count);
      count_holder(job);
      mapped_at = sdk_now_ms();
      maps = 0;
      continue;
    }

    if (got == 0u) {
      forget_holder(job, block);
      note_unanswered(job, block);
    } else {
      rc = accept_block(job, block, job->data, got);
      useful_at = sdk_now_ms();
    }

    unpick(o, block);
  }

  while (w.open > 0u) {
    if (w.blocks[--w.open] != MAP_QUESTION) {
      note_unanswered(job, w.blocks[w.open]);
      unpick(o, w.blocks[w.open]);
    }
  }

  return rc;
}

/* Leave a greeted connection for a worker, in place of any other */
static void keep_ready(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn) {
  pthread_mutex_lock(&o->lock);

  pudn_secure_conn *old = o->ready;

  o->ready = conn;

  if (conn != NULL) {
    o->ready_peer = *peer;
  }

  pthread_mutex_unlock(&o->lock);

  if (old != NULL) {
    close(old->fd);
    free(old);
  }
}

static int take_ready(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn) {
  pthread_mutex_lock(&o->lock);

  pudn_secure_conn *found = o->ready;

  if (found != NULL && (o->ready_peer.kind != peer->kind || strcmp(o->ready_peer.address, peer->address) != 0)) {
    found = NULL;
  }

  if (found != NULL) {
    o->ready = NULL;
  }

  pthread_mutex_unlock(&o->lock);

  if (found == NULL) {
    return 0;
  }

  *conn = *found;
  free(found);

  return 1;
}

typedef struct {
  peer_kind kind;
  uint32_t lately_most;             /* The longest wait for a source that gave blocks lately, 0 for no such limit */
  uint32_t nothing_base;            /* The first wait after somebody had nothing for us */
} retry_rule;

static const retry_rule RETRY_RULES[] = {
  { PEER_DIRECT, 0u, RETRY_BASE_MS }, { PEER_RELAY, RELAY_SOON_MS, RELAY_AGAIN_MS }, { PEER_WEB, 0u, RETRY_BASE_MS }
};

/* How long a source that failed is left alone */
static uint64_t retry_wait(const sdk_peer *p, int32_t rc, uint64_t now) {
  const retry_rule *rule = RETRY_RULES;

  while (rule->kind != p->kind) {
    ++rule;
  }

  uint32_t shift = p->failures < RETRY_MAX_SHIFT ? p->failures : RETRY_MAX_SHIFT;
  uint64_t wait = (uint64_t)(rc == PUDN_SDK_ERR_NOT_FOUND ? rule->nothing_base : RETRY_BASE_MS) << shift;
  int lately = rule->lately_most != 0u && p->gave_at != 0u && now - p->gave_at < RELAY_LATELY_MS;

  return lately && wait > rule->lately_most ? rule->lately_most : wait;
}

static void finish_peer(sdk_object *o, uint32_t slot, int32_t rc, uint64_t delay) {
  pthread_mutex_lock(&o->lock);

  sdk_peer *p = &o->peers[slot];

  p->banned |= rc == PUDN_SDK_ERR_INTEGRITY;
  p->failures = rc == PUDN_SDK_OK ? 0u : p->failures + 1u;

  uint64_t now = sdk_now_ms();

  p->retry_at = now + (rc == PUDN_SDK_OK ? delay : retry_wait(p, rc, now));
  p->active = 0;
  sdk_rank_leave(&p->rank, now);
  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
}

/* The greeting goes out with the question, so its answers wait for the download */
static int32_t describe_wire(sdk_object *o, const sdk_peer *peer, char **json, size_t *len) {
  pudn_secure_conn *conn = (pudn_secure_conn *)malloc(sizeof(*conn));

  if (conn == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  int32_t rc = sdk_peer_dial(o, peer, conn);

  if (rc != PUDN_SDK_OK) {
    free(conn);

    return rc;
  }

  rc = sdk_peer_descriptor(o, peer, conn, json, len);

  if (rc != PUDN_SDK_OK) {
    close(conn->fd);
    free(conn);

    return rc;
  }

  keep_ready(o, peer, conn);

  return rc;
}

static int32_t pull_wire(const pull_job *job) {
  sdk_object *o = job->object;
  sdk_mirror *mirror = &o->session->mirror;
  int relayed = job->peer->kind == PEER_RELAY;
  pudn_secure_conn conn;
  int heard = take_ready(o, job->peer, &conn);
  int32_t rc = PUDN_SDK_OK;

  pudn_net_set_pacer(sdk_peer_pace, o);

  if (heard) {
    wait_at_most(job, pudn_net_wait_ms(GREETING_BYTES));

    if (sdk_peer_hear(o, &conn, job->peer->kind, job->map, o->desc->block_count) != PUDN_SDK_OK) {
      close(conn.fd); /* It was kept too long */
      heard = 0;
    } else {
      note_connected(job);
    }
  }

  if (!heard) {
    pudn_net_set_deadline(0u, NULL, NULL);
    rc = sdk_peer_dial(o, job->peer, &conn);

    if (rc != PUDN_SDK_OK) {
      pudn_net_set_pacer(NULL, NULL);

      return rc;
    }

    wait_at_most(job, pudn_net_wait_ms(GREETING_BYTES));
    memset(job->map, 1, o->desc->block_count);
    rc = relayed && sdk_mirror_meet(mirror, conn.tx_key) ? PUDN_SDK_ERR_NOT_FOUND : sdk_peer_greet(o, &conn, job->peer->kind);
  }

  if (rc == PUDN_SDK_OK) {
    rc = pull_blocks(job, &conn, heard);
  }

  pudn_net_set_deadline(0u, NULL, NULL);
  pudn_net_set_pacer(NULL, NULL);

  /* The other end may be us, and knew it first */
  rc = rc == PUDN_SDK_ERR_NET && relayed && sdk_mirror_met(mirror, conn.tx_key) ? PUDN_SDK_ERR_NOT_FOUND : rc;
  (void)pudn_secure_send_frame(&conn, PUDN_WIRE_BYE, NULL, 0u);
  close(conn.fd);

  return rc;
}

static int32_t is_stopped(void *object) {
  return sdk_object_stopped((sdk_object *)object);
}

static int32_t describe_web(sdk_object *o, const sdk_peer *peer, char **json, size_t *len) {
  pudn_buf text = { NULL, 0u, 0u, 0 };
  sdk_web *web = NULL;
  int32_t rc = sdk_web_open(peer->address, o->session->local_only, &web);

  if (rc == PUDN_SDK_OK) {
    pudn_net_set_deadline(PUDN_DESC_WAIT_SEC * 1000u, is_stopped, o);
    rc = sdk_web_descriptor(web, &text);
    pudn_net_set_deadline(0u, NULL, NULL);
  }

  sdk_web_close(web);

  /* A page that is not the descriptor is common on web servers and no lie, so it only fails */
  if (rc == PUDN_SDK_OK && pudn_verify_descriptor(text.data, text.len, o->link.root_hex, o->link.meta_hex) != PUDN_PLAYER_OK) {
    rc = PUDN_SDK_ERR_NOT_FOUND;
  }

  if (rc != PUDN_SDK_OK) {
    pudn_buf_free(&text);

    return rc;
  }

  *json = text.data;
  *len = text.len;

  return PUDN_SDK_OK;
}

/* Claim the free blocks right after first, up to a run's size, and return the end */
static uint32_t claim_run(sdk_object *o, uint32_t first) {
  const pudn_descriptor *d = o->desc;
  uint64_t now = sdk_now_ms();
  uint32_t end = first + 1u;

  pthread_mutex_lock(&o->lock);

  while (end < d->block_count && !o->have[end] && o->want[end] && o->in_flight[end] == 0u && d->offsets[end + 1u] - d->offsets[first] <= WEB_RUN_BYTES) {
    o->in_flight[end] = 1u;
    o->asked_at[end] = now;
    sdk_object_sort(o, end++);
  }

  pthread_mutex_unlock(&o->lock);

  return end;
}

/* A reader that jumped elsewhere is served before the rest of a run is */
static int is_reader_elsewhere(sdk_object *o, uint32_t next, uint32_t end) {
  const uint64_t *offsets = o->desc->offsets;

  pthread_mutex_lock(&o->lock);

  uint32_t at = o->cursor;
  int elsewhere = o->cursor_at != 0u && sdk_now_ms() - o->cursor_at < SDK_INTEREST_MS && !o->have[at];

  if (at >= next && at < end) {
    elsewhere = elsewhere && offsets[at] - offsets[next] > WEB_SKIP_BYTES;
  } else {
    elsewhere = elsewhere && o->in_flight[at] == 0u;
  }

  pthread_mutex_unlock(&o->lock);

  return elsewhere;
}

/* Reads and checks one block. The flag silent tells that the server stopped sending, and not that it failed. */
static int32_t read_web_block(const pull_job *job, sdk_web *web, uint32_t block, uint32_t patient_ms, int *silent) {
  sdk_object *o = job->object;
  size_t size = (size_t)(o->desc->offsets[block + 1u] - o->desc->offsets[block]);
  int32_t rc = PUDN_SDK_OK;
  uint64_t until = sdk_now_ms() + pudn_net_wait_ms(size);

  *silent = 0;

  for (size_t at = 0u; rc == PUDN_SDK_OK && at < size;) {
    size_t got = 0u;
    size_t left = size - at;
    uint64_t now = sdk_now_ms();

    if (now >= until) {
      rc = PUDN_SDK_ERR_NET;
      break;
    }

    wait_at_most(job, until - now < patient_ms ? (uint32_t)(until - now) : patient_ms);
    rc = sdk_web_read(web, job->data + at, left < WEB_CHUNK_BYTES ? left : WEB_CHUNK_BYTES, &got);
    *silent = rc != PUDN_SDK_OK && pudn_net_is_expired() && sdk_now_ms() < until;
    sdk_peer_pace(o, 0, got);
    at += got;
  }

  if (rc != PUDN_SDK_OK) {
    note_unanswered(job, block);

    return rc;
  }

  return accept_block(job, block, job->data, size);
}

/* A web server answers one request at a time, so ask for neighbouring blocks together */
static int32_t pull_web(const pull_job *job) {
  sdk_object *o = job->object;
  sdk_web *web = NULL;
  uint32_t seed = job->seed;
  uint32_t silences = 0u;
  pull_window line; /* Only for how quick the server is */
  uint64_t useful_at = sdk_now_ms();

  window_open(&line, o->desc->max_block_bytes);

  int32_t rc = sdk_web_open(job->peer->address, o->session->local_only, &web);

  memset(job->map, 1, o->desc->block_count);

  if (rc == PUDN_SDK_OK) {
    note_connected(job);
  }

  while (rc == PUDN_SDK_OK && !is_over(o) && !is_let_go(job) && sdk_now_ms() - useful_at < WORKER_IDLE_MS) {
    uint32_t block = 0u;

    if (!pick_block(o, job->map, &seed, &line, &block)) {
      nap(o, STEP_MS);
      continue;
    }

    uint32_t end = claim_run(o, block);

    for (uint32_t b = block; b < end; ++b) {
      sdk_activity_note(o, ACTIVITY_ASK, (activity_facts) { .party = job->peer->number, .index = b, .size = end - block });
    }

    rc = sdk_web_seek(web, o->desc, o->desc->offsets[block], o->desc->offsets[end]);

    uint64_t asked = sdk_now_ms();
    int silent = 0;
    int leaves = 0;

    for (uint32_t first = block; block < end; ++block) {
      if (rc == PUDN_SDK_OK && !leaves) {
        rc = read_web_block(job, web, block, WEB_SILENT_MS << silences, &silent);

        uint64_t took = sdk_now_ms() - asked;

        line.delay = rc == PUDN_SDK_OK && block == first && took < line.delay ? took : line.delay;
        silences = rc == PUDN_SDK_OK ? 0u : silences;
        leaves = is_reader_elsewhere(o, block + 1u, end);
      } else {
        note_unanswered(job, block);
      }

      unpick(o, block);
    }

    if (silent && silences < WEB_MOST_SILENCES) {
      ++silences;
      rc = PUDN_SDK_OK;
    }

    useful_at = sdk_now_ms();
  }

  pudn_net_set_deadline(0u, NULL, NULL);
  sdk_web_close(web);

  return rc;
}

/* How each kind of source gives the descriptor and the blocks */
typedef struct {
  peer_kind kind;
  int32_t (*describe)(sdk_object *o, const sdk_peer *peer, char **json, size_t *len);
  int32_t (*pull)(const pull_job *job);
} source_kind;

static const source_kind SOURCE_KINDS[] = {
  { PEER_DIRECT, describe_wire, pull_wire }, { PEER_RELAY, describe_wire, pull_wire }, { PEER_WEB, describe_web, pull_web }
};

static const source_kind *source_of(peer_kind kind) {
  size_t i = 0u;

  while (SOURCE_KINDS[i].kind != kind) {
    ++i;
  }

  return &SOURCE_KINDS[i];
}

/* A source that has nothing more to do rests; one that failed says why */
static void note_parted(sdk_object *o, const sdk_peer *peer, int32_t rc) {
  int rests = rc == PUDN_SDK_OK || (rc != PUDN_SDK_ERR_INTEGRITY && o->desc != NULL && is_over(o));

  sdk_activity_note(o, rests ? ACTIVITY_REST : ACTIVITY_LOST, (activity_facts) { .party = peer->number, .code = rc });
}

static void *worker_main(void *arg) {
  worker_job job = *(worker_job *)arg;

  free(arg);

  sdk_object *o = job.object;
  pudn_session *s = o->session;

  pthread_mutex_lock(&o->lock);

  sdk_peer peer = o->peers[job.slot];

  pthread_mutex_unlock(&o->lock);

  size_t cap = o->desc->max_block_bytes > WORKER_MIN_FRAME_BYTES ? o->desc->max_block_bytes : WORKER_MIN_FRAME_BYTES;
  uint8_t *data = (uint8_t *)malloc(cap);
  uint8_t *map = (uint8_t *)calloc(o->desc->block_count, 1u);
  uint8_t *counted = (uint8_t *)calloc(o->desc->block_count, 1u);
  const pull_job pull = { o, &peer, job.slot, data, cap, map, counted, (uint32_t)sdk_now_ms() ^ (job.slot * 2654435761u) };

  sdk_activity_note(o, ACTIVITY_DIAL, (activity_facts) { .party = peer.number });

  int32_t rc = data != NULL && map != NULL && counted != NULL ? source_of(peer.kind)->pull(&pull) : PUDN_SDK_ERR_OOM;

  /* One that made room did not fail, whatever the end of its connection looked like */
  rc = rc == PUDN_SDK_ERR_NET && counted != NULL && is_let_go(&pull) ? PUDN_SDK_OK : rc;

  if (map != NULL && counted != NULL) {
    memset(map, 0, o->desc->block_count);
    count_holder(&pull);
  }

  free(data);
  free(map);
  free(counted);
  note_parted(o, &peer, rc);
  finish_peer(o, job.slot, rc, RETRY_BASE_MS);
  pthread_mutex_lock(&o->lock);
  o->workers--;
  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
  sdk_object_release(o);
  sdk_session_thread_done(s);

  return NULL;
}

/* The sources as the ranking sees them: free, trusted, and due for another try, or not. The object is locked. */
static uint32_t list_candidates(sdk_object *o, uint64_t now, sdk_candidate all[SDK_MAX_PEERS]) {
  for (uint32_t i = 0u; i < o->peer_count; ++i) {
    sdk_peer *p = &o->peers[i];

    all[i] = (sdk_candidate) { &p->rank, !p->active && !p->banned && p->retry_at <= now, p->failures > 0u };
  }

  return o->peer_count;
}

/* Claim the source that deserves a connection most */
static int claim_peer(sdk_object *o, uint32_t *slot) {
  sdk_candidate all[SDK_MAX_PEERS];
  uint64_t now = sdk_now_ms();

  pthread_mutex_lock(&o->lock);

  uint32_t count = list_candidates(o, now, all);
  uint32_t next = sdk_rank_next(all, count, now);

  if (next < count) {
    o->peers[next].active = 1;
    sdk_rank_seat(&o->peers[next].rank, now);
    *slot = next;
  }

  pthread_mutex_unlock(&o->lock);

  return next < count;
}

/* With every connection in use, the slowest sources make room for others that wait */
static void rank_peers(sdk_object *o) {
  sdk_candidate all[SDK_MAX_PEERS];
  uint64_t now = sdk_now_ms();

  pthread_mutex_lock(&o->lock);

  if (now - o->ranked_at >= RANK_EVERY_MS) {
    o->ranked_at = now;
    (void)sdk_rank_swap(all, list_candidates(o, now, all), SDK_MAX_WORKERS, now);
  }

  pthread_mutex_unlock(&o->lock);
}

static uint32_t worker_count(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  uint32_t n = o->workers;

  pthread_mutex_unlock(&o->lock);

  return n;
}

static void start_workers(sdk_object *o) {
  uint32_t slot = 0u;

  while (worker_count(o) < SDK_MAX_WORKERS && claim_peer(o, &slot)) {
    worker_job *job = (worker_job *)malloc(sizeof(*job));

    if (job != NULL) {
      job->object = o;
      job->slot = slot;
      sdk_object_retain(o);
      pthread_mutex_lock(&o->lock);
      o->workers++;
      pthread_mutex_unlock(&o->lock);

      if (sdk_session_spawn(o->session, worker_main, job)) {
        continue;
      }

      pthread_mutex_lock(&o->lock);
      o->workers--;
      pthread_mutex_unlock(&o->lock);
      sdk_object_release(o);
      free(job);
    }

    finish_peer(o, slot, PUDN_SDK_ERR_OOM, 0u);

    return;
  }
}

static int32_t on_hash_progress(void *user, uint64_t done, uint64_t total) {
  sdk_object *o = (sdk_object *)user;

  (void)total;
  pthread_mutex_lock(&o->lock);
  o->hashed_bytes = done;
  pthread_mutex_unlock(&o->lock);
  atomic_store(&o->session->dirty, 1);

  return sdk_object_stopped(o);
}

static int load_seed(pudn_session *s, uint8_t seed[32]) {
  char hex[PUDN_SDK_TOKEN_BYTES];

  if (sdk_persist_secret(s, "publisher.key", hex) != PUDN_SDK_OK) {
    return 0;
  }

  for (size_t i = 0u; i < 32u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    seed[i] = (uint8_t)byte;
  }

  return 1;
}

/* What was found while the files of one object are read for the first time */
typedef struct {
  sdk_object *object;
  sdk_edits *edits;
  uint32_t cleaned;
  uint32_t unchecked;
  char refused[160];
} place_search;

static int32_t look_for_place(void *user, int fd, const pudn_bundle_file *file) {
  place_search *p = (place_search *)user;
  location_source source = { fd, NULL, file->length };
  location_finding finding = LOCATION_UNKNOWN;

  if (sdk_object_stopped(p->object)) {
    return PUDN_PLAYER_ERR_CANCELLED;
  }

  int32_t rc = sdk_location_look(&source, file->rel_path, file->offset, p->edits, &finding);

  if (rc != PUDN_SDK_OK) {
    return rc == PUDN_SDK_ERR_OOM ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_ERR_IO;
  }

  p->cleaned += finding == LOCATION_FOUND;
  p->unchecked += finding == LOCATION_UNKNOWN;

  if (finding == LOCATION_UNKNOWN && p->object->location == PUDN_LOCATION_REMOVE) {
    snprintf(p->refused, sizeof(p->refused), "Whether %.89s tells where it was taken could not be checked.",
             strlen(file->rel_path) < 90u ? file->rel_path : "one of the files");

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  return PUDN_PLAYER_OK;
}

static void leave_place_out(void *user, uint64_t offset, uint8_t *data, size_t len) {
  sdk_edits_apply(((const place_search *)user)->edits, offset, data, len);
}

/* From now on every read of the object goes through the edits, also after a restart */
static int32_t keep_search(sdk_object *o, place_search *p) {
  pthread_mutex_lock(&o->lock);
  o->cleaned = p->cleaned;
  o->unchecked = p->unchecked;
  sdk_edits_free(o->edits);
  o->edits = p->edits;
  p->edits = NULL;
  pthread_mutex_unlock(&o->lock);

  return sdk_persist_edits(o);
}

static void hash_object(sdk_object *o) {
  uint8_t seed[32];
  pudn_descriptor *desc = NULL;
  pudn_buf json = { NULL, 0u, 0u, 0 };

  sdk_object_set_state(o, PUDN_STATE_HASHING, NULL);

  pudn_publish_options options = { o->block_size, o->name[0] != '\0' ? o->name : NULL, NULL, on_hash_progress, o, NULL };
  place_search places = { o, NULL, 0u, 0u, "" };
  pudn_publish_filter filter = { look_for_place, leave_place_out, &places };

  if (o->location != PUDN_LOCATION_KEEP) {
    places.edits = (sdk_edits *)calloc(1u, sizeof(*places.edits));
    options.filter = &filter;

    if (places.edits == NULL) {
      sdk_object_set_state(o, PUDN_STATE_ERROR, "Out of memory.");

      return;
    }
  }

  if (o->sign) {
    if (!load_seed(o->session, seed)) {
      sdk_edits_free(places.edits);
      sdk_object_set_state(o, PUDN_STATE_ERROR, "Could not read the publisher key.");

      return;
    }

    options.signing_seed = seed;
  }

  int32_t rc = pudn_publish_build(o->path, &options, &desc);

  memset(seed, 0, sizeof(seed));

  if (rc == PUDN_PLAYER_OK) {
    rc = pudn_descriptor_encode(desc, &json);
  }

  if (rc != PUDN_PLAYER_OK) {
    pudn_descriptor_free(desc);
    pudn_buf_free(&json);
    sdk_edits_free(places.edits);

    if (!sdk_object_stopped(o)) {
      pthread_mutex_lock(&o->lock);
      o->unchecked = places.unchecked;
      pthread_mutex_unlock(&o->lock);
      sdk_object_set_state(o, PUDN_STATE_ERROR,
                           places.refused[0] != '\0' ? places.refused : rc == PUDN_PLAYER_ERR_IO ? "Could not read the files, or they changed while being read."
                                                    : "These files cannot be shared: too many, too large, or a name that other systems reject.");
    }

    return;
  }

  uint32_t blocks = desc->block_count;
  int32_t kept = keep_search(o, &places);

  if (sdk_object_set_descriptor(o, desc, json.data, json.len) != PUDN_SDK_OK || kept != PUDN_SDK_OK || sdk_persist_descriptor(o) != PUDN_SDK_OK) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "Could not save the descriptor.");

    return;
  }

  for (uint32_t i = 0u; i < blocks; ++i) {
    (void)sdk_object_mark(o, i, 1);
  }

  sdk_activity_note(o, ACTIVITY_READY, (activity_facts) { 0 });
}

/* Ask each known peer for the descriptor until one gives the right one */
static void resolve_object(sdk_object *o) {
  sdk_object_set_state(o, PUDN_STATE_RESOLVING, NULL);

  while (!sdk_object_stopped(o)) {
    uint32_t slot = 0u;

    if (!claim_peer(o, &slot)) {
      nap(o, STEP_MS);
      continue;
    }

    pthread_mutex_lock(&o->lock);

    sdk_peer peer = o->peers[slot];

    pthread_mutex_unlock(&o->lock);

    char *json = NULL;
    size_t len = 0u;

    sdk_activity_note(o, ACTIVITY_DIAL, (activity_facts) { .party = peer.number });

    int32_t rc = source_of(peer.kind)->describe(o, &peer, &json, &len);

    note_parted(o, &peer, rc);
    finish_peer(o, slot, rc, 0u);

    if (rc != PUDN_SDK_OK) {
      continue;
    }

    pudn_descriptor *desc = NULL;

    if (pudn_descriptor_parse(json, len, &desc) != PUDN_PLAYER_OK) {
      free(json);
      continue;
    }

    pthread_mutex_lock(&o->lock);

    char terms[65];

    sdk_terms(desc->name, desc->total_bytes, desc->file_count, terms);

    int kept = o->terms[0] == '\0' || strcmp(o->terms, terms) == 0;

    pthread_mutex_unlock(&o->lock);

    if (!kept) { /* The person here agreed to something else */
      pudn_descriptor_free(desc);
      free(json);
      sdk_object_set_state(o, PUDN_STATE_ERROR, "This is not what the sender announced.");

      return;
    }

    if (sdk_object_set_descriptor(o, desc, json, len) != PUDN_SDK_OK || sdk_persist_descriptor(o) != PUDN_SDK_OK) {
      sdk_object_set_state(o, PUDN_STATE_ERROR, "Could not save the descriptor.");
    }

    if (o->desc != NULL) {
      sdk_activity_note(o, ACTIVITY_READY, (activity_facts) { 0 });
    }

    return;
  }
}

/* Choose a place on disk, or return to the one chosen before */
static int32_t open_storage(sdk_object *o) {
  char *path = NULL;
  char *part = NULL;

  if (o->part != NULL && sdk_storage_check(o->desc, o->part) == PUDN_SDK_OK) {
    return PUDN_SDK_OK;
  }

  for (uint32_t i = 0u; i < o->desc->block_count; ++i) {
    sdk_object_mark(o, i, 0); /* The unfinished files are gone, so start over */
  }

  pthread_mutex_lock(&o->lock);

  char *folder = sdk_strdup(o->download_dir);

  pthread_mutex_unlock(&o->lock);

  int32_t rc = folder != NULL ? sdk_storage_reserve(o->desc, folder, o->desc->name, &path, &part) : PUDN_SDK_ERR_OOM;

  if (rc == PUDN_SDK_OK) {
    rc = sdk_storage_prepare(o->desc, part);
    pthread_mutex_lock(&o->lock);
    free(o->path);
    free(o->part);
    o->path = path;
    o->part = part;

    if (strcmp(folder, o->download_dir) != 0 && o->moves_to == NULL) {
      /* Another folder was chosen meanwhile, so the files go there as those of any other download do */
      o->moves_to = o->download_dir;
      o->download_dir = folder;
      folder = NULL;
      o->yields = 1;
    }

    pthread_mutex_unlock(&o->lock);

    /* At once, or a crash would leave the files behind and begin again beside them */
    (void)sdk_persist_save(o->session);
  }

  free(folder);

  return rc;
}

static void count_missing(sdk_object *o, uint32_t *wanted, uint32_t *all) {
  pthread_mutex_lock(&o->lock);
  *all = o->desc->block_count - o->done_blocks;
  *wanted = sdk_choice_open(o->choice);
  pthread_mutex_unlock(&o->lock);
}

/* Tells how far a check is, up to a block */
static void note_checked(sdk_object *o, uint32_t block) {
  pthread_mutex_lock(&o->lock);
  o->hashed_bytes = o->desc->offsets[block];
  pthread_mutex_unlock(&o->lock);
}

static uint32_t reread_all(sdk_object *o) {
  uint32_t bad = 0u;
  uint8_t *data = (uint8_t *)malloc((size_t)o->desc->max_block_bytes + 1u);

  for (uint32_t i = 0u; data != NULL && i < o->desc->block_count && !sdk_object_stopped(o); ++i) {
    note_checked(o, i);

    if (sdk_storage_read(o->desc, o->part, NULL, i, data) != PUDN_SDK_OK) {
      sdk_object_mark(o, i, 0);
      ++bad;
    }
  }

  free(data);

  return data != NULL ? bad : o->desc->block_count;
}

/* Give the finished content its final name without replacing anything */
static int32_t publish_result(sdk_object *o) {
  struct stat st;
  int32_t rc = sdk_storage_sync(o->desc, o->part);
  char *path = NULL;
  char *unused = NULL;

  if (rc == PUDN_SDK_OK && lstat(o->path, &st) == 0) {
    rc = sdk_storage_reserve(o->desc, o->download_dir, o->desc->name, &path, &unused);
    free(unused);
  }

  pthread_mutex_lock(&o->lock);

  if (path != NULL) {
    free(o->path);
    o->path = path;
  }

  if (rc == PUDN_SDK_OK && rename(o->part, o->path) != 0) {
    rc = PUDN_SDK_ERR_IO;
  }

  if (rc == PUDN_SDK_OK) {
    free(o->part);
    o->part = NULL;
  }

  pthread_mutex_unlock(&o->lock);

  return rc;
}

static void note_finished(sdk_object *o) {
  pthread_mutex_lock(&o->lock);
  o->finished_at = o->finished_at == 0 ? (int64_t)time(NULL) : o->finished_at;
  pthread_mutex_unlock(&o->lock);
}

static void download_object(sdk_object *o) {
  for (int round = 0; round < VERIFY_ROUNDS; ++round) {
    uint32_t wanted = 1u;
    uint32_t all = 1u;

    if (open_storage(o) != PUDN_SDK_OK) {
      char text[160];

      snprintf(text, sizeof(text), "Could not create the download: %.100s", strerror(errno));
      sdk_object_set_state(o, PUDN_STATE_ERROR, text);

      return;
    }

    count_missing(o, &wanted, &all);

    if (wanted > 0u) {
      sdk_object_set_state(o, PUDN_STATE_DOWNLOADING, NULL);
    }

    while (wanted > 0u && !sdk_object_stopped(o)) {
      start_workers(o);
      rank_peers(o);
      nap(o, STEP_MS);
      count_missing(o, &wanted, &all);
    }

    while (all == 0u && worker_count(o) > 0u) {
      nap(o, STEP_MS);
    }

    if (sdk_object_stopped(o)) {
      return;
    }

    if (all > 0u) {
      sdk_object_set_state(o, PUDN_STATE_PARTIAL, NULL);

      return;
    }

    sdk_object_set_state(o, PUDN_STATE_VERIFYING, NULL);

    if (reread_all(o) == 0u && !sdk_object_stopped(o)) {
      int32_t rc = publish_result(o);

      note_finished(o);
      sdk_object_set_state(o, rc == PUDN_SDK_OK ? PUDN_STATE_SEEDING : PUDN_STATE_ERROR,
                           rc == PUDN_SDK_OK ? NULL : "Could not move the finished download into place.");

      return;
    }
  }

  if (!sdk_object_stopped(o)) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "The disk keeps returning different bytes than were written.");
  }
}

static int take_run_slot(sdk_object *o) {
  pudn_session *s = o->session;

  while (!sdk_object_stopped(o)) {
    pthread_mutex_lock(&s->lock);

    int taken = s->running < SDK_MAX_RUNNING;

    s->running += taken ? 1u : 0u;
    pthread_mutex_unlock(&s->lock);

    if (taken) {
      return 1;
    }

    nap(o, STEP_MS);
  }

  return 0;
}

static void give_run_slot(pudn_session *s) {
  pthread_mutex_lock(&s->lock);
  s->running--;
  pthread_mutex_unlock(&s->lock);
}

/* Work that is done whether the object is paused or not. The object is locked. */
static int has_chore(const sdk_object *o) {
  return o->desc != NULL && (o->checks || o->moves_to != NULL);
}

static int32_t is_dropped(void *object) {
  sdk_object *o = (sdk_object *)object;

  pthread_mutex_lock(&o->lock);

  int dropped = o->removed || atomic_load(&o->session->stopping);

  pthread_mutex_unlock(&o->lock);

  return dropped;
}

/*
 * Reads every block, also those that nobody said are there. Files of a download
 * that are gone or changed their length are laid out again, and what they lack is
 * fetched afterwards.
 */
static void check_object(sdk_object *o) {
  const char *root = o->part != NULL ? o->part : o->path;
  uint8_t *data = (uint8_t *)malloc((size_t)o->desc->max_block_bytes + 1u);

  if (root == NULL || data == NULL) {
    free(data);

    return;
  }

  sdk_object_set_state(o, PUDN_STATE_VERIFYING, NULL);

  int whole = sdk_storage_check(o->desc, root) == PUDN_SDK_OK || (o->owned && sdk_storage_prepare(o->desc, root) == PUDN_SDK_OK);
  uint32_t bad = 0u;

  for (uint32_t i = 0u; whole && i < o->desc->block_count && !is_dropped(o); ++i) {
    note_checked(o, i);

    int good = sdk_storage_read(o->desc, root, o->edits, i, data) == PUDN_SDK_OK;

    (void)sdk_object_mark(o, i, good || !o->owned);
    bad += good ? 0u : 1u;
  }

  free(data);

  if (!whole || (bad > 0u && !o->owned)) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "The files were moved, deleted, or changed.");
  } else {
    sdk_object_set_state(o, PUDN_STATE_QUEUED, NULL);
  }
}

/* One folder may have several names, so the folders themselves are compared */
static int is_in_folder(const char *path, const char *folder) {
  struct stat here;
  struct stat there;
  char *parent = sdk_strdup(path);
  char *slash = parent != NULL ? strrchr(parent, '/') : NULL;

  if (slash != NULL) {
    slash[slash == parent ? 1 : 0] = '\0';
  }

  int same = slash != NULL && stat(parent, &here) == 0 && stat(folder, &there) == 0 && here.st_dev == there.st_dev && here.st_ino == there.st_ino;

  free(parent);

  return same;
}

/* The object is locked, and what it held before is left to the caller */
static void take_place(sdk_object *o, char *home, char *path, char *part) {
  free(o->download_dir);
  o->download_dir = home;
  o->path = path;
  o->part = part;
}

/* Readers find the files at the old place or at the new one, whenever they look */
static int32_t change_place(sdk_object *o, const char *folder) {
  if (is_in_folder(o->path, folder)) {
    return PUDN_SDK_OK;
  }

  char *path = NULL;
  char *part = NULL;
  char *old_path = o->path;
  char *old_part = o->part;
  const char *from = old_part != NULL ? old_part : old_path;
  char *home = sdk_strdup(folder);
  int32_t rc = home != NULL ? sdk_storage_reserve(o->desc, folder, o->desc->name, &path, &part) : PUDN_SDK_ERR_OOM;

  if (rc != PUDN_SDK_OK) {
    free(home);

    return rc;
  }

  const char *to = old_part != NULL ? part : path;

  pthread_mutex_lock(&o->lock);

  int moved = rename(from, to) == 0;
  int far = !moved && errno == EXDEV;

  if (moved) {
    take_place(o, home, path, old_part != NULL ? part : NULL);
  }

  pthread_mutex_unlock(&o->lock);
  rc = moved ? PUDN_SDK_OK : far ? sdk_storage_copy(o->desc, from, to, is_dropped, o) : PUDN_SDK_ERR_IO;

  if (rc != PUDN_SDK_OK) {
    free(home);
    free(path);
    free(part);

    return rc;
  }

  if (far) {
    pthread_mutex_lock(&o->lock);
    take_place(o, home, path, old_part != NULL ? part : NULL);
    pthread_mutex_unlock(&o->lock);
  }

  rc = sdk_persist_save(o->session);

  if (far && rc == PUDN_SDK_OK) {
    (void)sdk_storage_delete(o->desc, old_part != NULL ? old_part : old_path);
  }

  if (old_part == NULL) {
    free(part);
  }

  free(old_path);
  free(old_part);

  return PUDN_SDK_OK;
}

static void move_object(sdk_object *o, const char *folder) {
  sdk_object_set_state(o, PUDN_STATE_MOVING, NULL);

  int32_t rc = change_place(o, folder);

  if (rc == PUDN_SDK_OK || rc == PUDN_SDK_ERR_CANCELLED) {
    sdk_object_set_state(o, PUDN_STATE_QUEUED, NULL);
  } else {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "Could not move the files. They are where they were.");
  }
}

/* Nobody else writes to the files while they are read through or moved */
static void do_chores(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  while (has_chore(o) && o->workers > 0u) {
    o->yields = 1;
    pthread_cond_broadcast(&o->changed);
    pthread_mutex_unlock(&o->lock);
    nap(o, STEP_MS);
    pthread_mutex_lock(&o->lock);
  }

  int checks = has_chore(o) && o->checks;
  char *folder = has_chore(o) ? o->moves_to : NULL;

  o->checks = checks ? 0 : o->checks;
  o->moves_to = folder != NULL ? NULL : o->moves_to;
  o->yields = checks || folder != NULL ? 0 : o->yields;
  o->moving = folder != NULL;
  pthread_mutex_unlock(&o->lock);

  if (folder != NULL) {
    move_object(o, folder);
    free(folder);
    pthread_mutex_lock(&o->lock);
    o->moving = 0;
    pthread_mutex_unlock(&o->lock);
  }

  if (checks) {
    check_object(o);
  }
}

void sdk_transfer_check(sdk_object *o) {
  pthread_mutex_lock(&o->lock);
  o->checks = 1;
  o->yields = o->runner_live;

  if (o->state == PUDN_STATE_ERROR) {
    o->state = PUDN_STATE_QUEUED;
    o->error[0] = '\0';
  }

  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
  sdk_transfer_start(o);
}

/* A download that has no files yet only takes another way. The last wish counts, also when it is to stay. */
int32_t sdk_transfer_move(sdk_object *o, const char *folder) {
  char *copy = sdk_strdup(folder);

  if (copy == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_lock(&o->lock);

  int placed = o->path != NULL;

  if (placed && o->moves_to == NULL && !o->moving && is_in_folder(o->path, folder)) {
    pthread_mutex_unlock(&o->lock);
    free(copy);

    return PUDN_SDK_OK;
  }

  char **slot = placed ? &o->moves_to : &o->download_dir;

  free(*slot);
  *slot = copy;
  o->yields = placed && o->runner_live;

  if (placed && o->state == PUDN_STATE_ERROR) {
    o->state = PUDN_STATE_QUEUED;
    o->error[0] = '\0';
  }

  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);

  if (placed) {
    sdk_transfer_start(o);
  }

  return PUDN_SDK_OK;
}

static int is_unfinished(const sdk_object *o) {
  return o->owned && (o->desc == NULL || o->part != NULL || o->path == NULL);
}

/* A finished download lost blocks, so it is an unfinished one again */
static void reopen_download(sdk_object *o) {
  size_t cap = strlen(o->path) + sizeof(".pudnpart");
  char *part = (char *)malloc(cap);

  if (part != NULL) {
    snprintf(part, cap, "%s.pudnpart", o->path);
    pthread_mutex_lock(&o->lock);

    if (rename(o->path, part) == 0) {
      o->part = part;
      part = NULL;
    }

    pthread_mutex_unlock(&o->lock);
    free(part);
  }

  if (o->part == NULL) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "Could not reopen the damaged download.");
  }
}

/* Describes files that are shared, or makes sure that finished ones are still there */
static void settle_object(sdk_object *o) {
  uint32_t wanted = 0u;
  uint32_t all = 0u;

  if (o->desc == NULL) {
    hash_object(o);

    if (o->desc != NULL) {
      note_finished(o);
    }
  }

  if (o->desc == NULL || sdk_object_stopped(o)) {
    return;
  }

  if (sdk_storage_check(o->desc, o->path) != PUDN_SDK_OK) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "The files were moved, deleted, or changed.");

    return;
  }

  count_missing(o, &wanted, &all);

  if (all == 0u) {
    sdk_object_set_state(o, PUDN_STATE_SEEDING, NULL);
  } else {
    reopen_download(o);
  }
}

/* One that was to be looked at first waits for the person as soon as it is known */
static void hold_object(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int held = o->hold && o->desc != NULL;

  o->paused |= held;
  o->hold = held ? 0 : o->hold;
  pthread_mutex_unlock(&o->lock);

  if (held) {
    (void)sdk_persist_add(o);
  }
}

static void fetch_object(sdk_object *o) {
  if (!sdk_queue_enter(o)) {
    sdk_object_set_state(o, PUDN_STATE_QUEUED, NULL);

    return;
  }

  if (o->desc == NULL) {
    resolve_object(o);
    hold_object(o);
  }

  if (o->desc != NULL && !sdk_object_stopped(o)) {
    download_object(o);
  }

  sdk_queue_leave(o);
}

static void run_object(sdk_object *o) {
  pudn_session *s = o->session;

  do_chores(o);

  if (!is_unfinished(o)) {
    if (!take_run_slot(o)) {
      return;
    }

    settle_object(o);
    give_run_slot(s);
  }

  if (is_unfinished(o) && !sdk_object_stopped(o)) {
    fetch_object(o);
  }

  keep_ready(o, NULL, NULL);
}

static void *runner_main(void *arg) {
  sdk_object *o = (sdk_object *)arg;
  pudn_session *s = o->session;
  int again = 1;

  while (again) {
    run_object(o);

    while (worker_count(o) > 0u && sdk_object_stopped(o)) {
      nap(o, STEP_MS);
    }

    pthread_mutex_lock(&o->lock);
    again = (o->rerun || o->yields) && (!o->paused || has_chore(o)) && !o->removed && !atomic_load(&s->stopping);
    o->rerun = 0;
    o->yields = 0;
    o->runner_live = again;

    if (o->paused && o->state != PUDN_STATE_ERROR) {
      o->state = PUDN_STATE_PAUSED;
    }

    int paused = o->state == PUDN_STATE_PAUSED;

    pthread_cond_broadcast(&o->changed);
    pthread_mutex_unlock(&o->lock);
    atomic_store(&s->dirty, 1);

    if (paused) {
      sdk_activity_note(o, ACTIVITY_STATE, (activity_facts) { 0 });
    }
  }

  sdk_object_release(o);
  sdk_session_thread_done(s);

  return NULL;
}

/* Safe to call at any time; a busy runner simply goes around once more */
void sdk_transfer_start(sdk_object *o) {
  sdk_object_retain(o);
  pthread_mutex_lock(&o->lock);

  int start = (!o->paused || has_chore(o)) && !o->removed && !o->runner_live;

  o->rerun = o->runner_live;
  o->runner_live |= start;
  o->yields = start ? 0 : o->yields;
  pthread_mutex_unlock(&o->lock);

  if (start && sdk_session_spawn(o->session, runner_main, o)) {
    return;
  }

  if (start) {
    pthread_mutex_lock(&o->lock);
    o->runner_live = 0;
    pthread_mutex_unlock(&o->lock);
  }

  sdk_object_release(o);
}
