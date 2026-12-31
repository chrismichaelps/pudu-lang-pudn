/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The list of channels: owned and followed, kept on disk, told as JSON. Two
 * that meet show each other the best notice they have, and both leave with the
 * better one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "asked.h"
#include "channel.h"
#include "invite.h"
#include "pudn_accel.h"

#define CHANNEL_FILE "channels.json"
#define CHANNEL_FILE_BYTES (4u * 1024u * 1024u)
#define CHANNEL_LINK "channel/v1/"
#define DIALS_AT_ONCE 16u
#define DIALS_FOR_ONE 4u            /* While nothing is known, then one is enough */
#define CHECK_MS 45000u             /* And up to as much again by chance, so that nobody is asked by all at once */
#define SPREAD_MS 5000u             /* The same while there is news: everybody who hears it tells the next one */
#define RETRY_MOST_MS 60000u
#define DAY_S (24u * 60u * 60u)
#define LIFETIME_S (30u * DAY_S)
#define SHORTEST_S 60u
#define CLOCKS_APART_MS (10u * 60u * 1000u)

typedef enum { HEARD_FALSE = 0, HEARD_LESS, HEARD_SAME, HEARD_NEW } heard;

static uint64_t wall_ms(void) {
  struct timespec ts;

  (void)clock_gettime(CLOCK_REALTIME, &ts);

  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t wall_s(void) { return wall_ms() / 1000u; }

static void put_hex(pudn_buf *b, const uint8_t *bytes, size_t len) {
  for (size_t i = 0u; i < len; ++i) {
    pudn_buf_printf(b, "%02x", bytes[i]);
  }
}

/* Returns the count of bytes, or 0 when the text is something else */
static size_t take_hex(const char *text, uint8_t *out, size_t cap) {
  size_t len = text != NULL ? strlen(text) : 0u;

  if (len % 2u != 0u || len / 2u > cap || (len > 0u && strspn(text, "0123456789abcdef") != len)) {
    return 0u;
  }

  for (size_t i = 0u; i < len / 2u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(text + 2u * i, "%2x", &byte);
    out[i] = (uint8_t)byte;
  }

  return len / 2u;
}

static void wipe(void *memory, size_t len) {
  volatile uint8_t *p = (volatile uint8_t *)memory;

  while (len-- > 0u) {
    *p++ = 0u;
  }
}

static void release(sdk_channel *c) {
  sdk_channels *all = c->session->channels;

  pthread_mutex_lock(&all->lock);

  int last = --c->refs == 0u;

  pthread_mutex_unlock(&all->lock);

  if (!last) {
    return;
  }

  sdk_place_close(c->place);
  sdk_object_release(c->place);
  free(c->folder);
  wipe(c->seed, sizeof(c->seed));
  free(c);
}

static sdk_channel *find_channel(const sdk_channels *all, const char *key) {
  sdk_channel *c = all->list;

  while (c != NULL && strcmp(c->key, key) != 0) {
    c = c->next;
  }

  return c;
}

/* Whether a link knew of a newer notice than the one held here */
static int is_outrun(const sdk_channel *c) { return c->len > 0u && c->now.kind != NOTICE_ENDED && c->now.number < c->floor; }

/* What is known now, with the lock held. The bytes were judged before. */
static void settle_on(sdk_channel *c, const uint8_t *bytes, size_t len, const notice *n) {
  if (n->kind == NOTICE_CURRENT && strcmp(n->root, c->now.root) != 0) {
    c->object[0] = '\0'; /* What was brought before stays, but is no longer what this is about */
    c->brought = 0;
    c->stopped = 0;
  }

  memcpy(c->bytes, bytes, len);
  c->len = len;
  c->now = *n;
  c->unsettled = 1;
  c->fetch = 0;
  c->error[0] = '\0';

  if (n->label[0] != '\0') {
    sdk_text_clean(c->label, sizeof(c->label), n->label, 0);
  }

  sdk_place_share(c->place);
  c->session->channels->dirty = 1;
}

static heard hear(sdk_channel *c, const uint8_t *bytes, size_t len) {
  notice n;

  if (len == 0u) {
    return HEARD_LESS;
  }

  if (len == c->len && memcmp(bytes, c->bytes, len) == 0) {
    return HEARD_SAME;
  }

  if (!notice_read(bytes, len, &n) || strcmp(n.key, c->key) != 0) {
    return HEARD_FALSE;
  }

  int ends = n.kind == NOTICE_ENDED;
  int wins = c->len == 0u || notice_beats(bytes, len, c->bytes, c->len);
  int rival = c->len > 0u && !ends && c->now.kind != NOTICE_ENDED && n.number == c->now.number;

  /* Below the floor a withdrawal still counts for what is held, and an end always does */
  int old = n.number < c->floor && (n.kind == NOTICE_CURRENT || (!ends && c->len == 0u));

  if ((!wins && !rival) || old) {
    return HEARD_LESS;
  }

  if (!notice_is_signed(bytes, len)) {
    return HEARD_FALSE;
  }

  if (rival && !c->conflict) {
    c->conflict = 1;
    c->session->channels->dirty = 1;
  }

  if (!wins) {
    return HEARD_LESS;
  }

  settle_on(c, bytes, len, &n);
  c->check_at = sdk_now_ms() + sdk_by_chance(SPREAD_MS);

  return HEARD_NEW;
}

/* Our mark and the best notice we have */
static size_t show(const sdk_channel *c, uint8_t out[CHANNEL_FRAME_BYTES]) {
  memcpy(out, c->mark, CHANNEL_MARK_BYTES);
  memcpy(out + CHANNEL_MARK_BYTES, c->bytes, c->len);

  return CHANNEL_MARK_BYTES + c->len;
}

/*
 * Answer somebody who came to a place of a channel. Returns the length of the
 * answer, or 0 when there is no such channel or the caller showed something false.
 */
size_t sdk_channel_answer(pudn_session *s, const char *root_hex, const uint8_t *shown, size_t len, uint8_t out[SDK_CHANNEL_ANSWER_BYTES]) {
  sdk_channels *all = s->channels;
  size_t size = 0u;

  _Static_assert(SDK_CHANNEL_ANSWER_BYTES == CHANNEL_FRAME_BYTES, "one size for both");

  if (len < CHANNEL_MARK_BYTES) {
    return 0u;
  }

  pthread_mutex_lock(&all->lock);

  sdk_channel *c = all->list;

  while (c != NULL && memcmp(c->place->link.root_hex, root_hex, 64u) != 0) {
    c = c->next;
  }

  if (c != NULL && hear(c, shown + CHANNEL_MARK_BYTES, len - CHANNEL_MARK_BYTES) != HEARD_FALSE) {
    size = show(c, out);
  }

  pthread_mutex_unlock(&all->lock);

  return size;
}

/* Going to others */

typedef struct {
  sdk_channel *channel;
  uint32_t slot;
} errand;

static heard compare(sdk_channel *c, pudn_secure_conn *conn) {
  sdk_channels *all = c->session->channels;
  uint8_t frame[CHANNEL_FRAME_BYTES];
  uint8_t kind = 0u;
  size_t len = 0u;
  heard end = HEARD_FALSE;

  pthread_mutex_lock(&all->lock);
  len = show(c, frame);
  pthread_mutex_unlock(&all->lock);

  if (pudn_secure_send_frame(conn, PUDN_WIRE_NOTE, frame, len) != PUDN_PLAYER_OK ||
      pudn_secure_recv_frame(conn, &kind, frame, sizeof(frame), &len) != PUDN_PLAYER_OK || kind != PUDN_WIRE_NOTE ||
      len < CHANNEL_MARK_BYTES || memcmp(frame, c->mark, CHANNEL_MARK_BYTES) == 0) {
    return HEARD_FALSE;
  }

  pthread_mutex_lock(&all->lock);
  end = hear(c, frame + CHANNEL_MARK_BYTES, len - CHANNEL_MARK_BYTES);

  if (end >= HEARD_SAME && !is_outrun(c)) {
    c->checked = wall_s();
  }

  pthread_mutex_unlock(&all->lock);

  return end;
}

static void *errand_main(void *arg) {
  errand job = *(errand *)arg;
  sdk_channel *c = job.channel;
  pudn_session *s = c->session;
  pudn_secure_conn conn;
  heard end = HEARD_FALSE;

  free(arg);
  pthread_mutex_lock(&c->place->lock);

  sdk_peer peer = c->place->peers[job.slot];

  pthread_mutex_unlock(&c->place->lock);

  if (sdk_peer_dial(c->place, &peer, &conn) == PUDN_SDK_OK) {
    end = compare(c, &conn);
    close(conn.fd);
  }

  sdk_way_finish(c->place, job.slot, end != HEARD_FALSE, RETRY_MOST_MS);
  pthread_mutex_lock(&s->channels->lock);

  /* Only what the owner signed makes us hurry, not somebody who claims to know nothing */
  if (end == HEARD_SAME) {
    c->check_at = sdk_now_ms() + CHECK_MS + sdk_by_chance(CHECK_MS);
  } else if (end == HEARD_LESS) {
    c->check_at = sdk_now_ms() + SPREAD_MS + sdk_by_chance(SPREAD_MS);
  }

  c->dials--;
  s->channels->dials--;
  pthread_mutex_unlock(&s->channels->lock);
  release(c);
  sdk_session_thread_done(s);

  return NULL;
}

static void visit_others(pudn_session *s) {
  sdk_channels *all = s->channels;
  uint64_t now = sdk_now_ms();

  for (;;) {
    uint32_t slot = 0u;

    pthread_mutex_lock(&all->lock);

    sdk_channel *c = all->dials < DIALS_AT_ONCE ? all->list : NULL;

    while (c != NULL && (now < c->check_at || c->dials >= (c->len == 0u ? DIALS_FOR_ONE : 1u) || !sdk_way_claim(c->place, now, &slot))) {
      c = c->next;
    }

    if (c != NULL) {
      c->refs++;
      c->dials++;
      all->dials++;
    }

    pthread_mutex_unlock(&all->lock);

    if (c == NULL) {
      return;
    }

    errand *job = (errand *)calloc(1u, sizeof(*job));

    if (job != NULL) {
      *job = (errand){ c, slot };
    }

    if (job == NULL || !sdk_session_spawn(s, errand_main, job)) {
      free(job);
      sdk_way_finish(c->place, slot, 0, RETRY_MOST_MS);
      pthread_mutex_lock(&all->lock);
      c->dials--;
      all->dials--;
      pthread_mutex_unlock(&all->lock);
      release(c);

      return;
    }
  }
}

/* Speaking as the owner, with the lock held */

/* Every notice of ours comes after all we know of, also when another device of ours signed those */
static int32_t speak(sdk_channel *c, notice n) {
  uint8_t bytes[NOTICE_MOST_BYTES];
  uint64_t now = wall_ms();

  if (!c->owns) {
    return PUDN_SDK_ERR_ARG;
  }

  if (c->len > 0u && c->now.kind == NOTICE_ENDED) {
    return PUDN_SDK_ERR_CANCELLED;
  }

  n.number = c->len > 0u && c->now.number >= now ? c->now.number + 1u : now;

  /* The end needs no higher number, so nobody can keep the owner from it */
  n.number = n.kind == NOTICE_ENDED && n.number > NOTICE_MOST_NUMBER ? NOTICE_MOST_NUMBER : n.number;
  n.issued = now / 1000u;
  n.expires = n.kind == NOTICE_CURRENT ? n.issued + c->lifetime : 0u;
  memcpy(n.label, c->label, sizeof(n.label));

  size_t len = notice_sign(&n, c->seed, bytes);

  if (len == 0u) {
    return PUDN_SDK_ERR_LIMIT;
  }

  settle_on(c, bytes, len, &n);
  c->check_at = 0u;

  return PUDN_SDK_OK;
}

/* Name the object that waited until all of it was read */
static void name_pending(sdk_channel *c) {
  notice n = { .kind = NOTICE_CURRENT };
  sdk_object *o = sdk_object_find(c->session, c->pending);
  const char *error = o == NULL ? "The object is gone." : NULL;
  int ready = 0;

  if (o != NULL) {
    pthread_mutex_lock(&o->lock);
    ready = o->desc != NULL && o->done_blocks == o->desc->block_count && o->state != PUDN_STATE_ERROR;
    error = o->state == PUDN_STATE_ERROR ? "The object could not be read." : NULL;

    if (ready) {
      memcpy(n.root, o->link.root_hex, sizeof(n.root));
      memcpy(n.meta, o->link.meta_hex, sizeof(n.meta));
      memcpy(n.name, o->desc->name, sizeof(n.name));
      n.bytes = o->desc->total_bytes;
      n.files = o->desc->file_count;
    }

    pthread_mutex_unlock(&o->lock);
    sdk_object_release(o);
  }

  if (!ready && error == NULL) {
    return;
  }

  if (ready && speak(c, n) != PUDN_SDK_OK) {
    error = "It could not be signed.";
  } else if (ready) {
    memcpy(c->object, c->pending, sizeof(c->object));
    c->brought = c->pending_brought;
  }

  c->pending[0] = '\0';
  snprintf(c->error, sizeof(c->error), "%s", error != NULL ? error : "");
  c->session->channels->dirty = 1;
}

/* Say it again long before it expires */
static void renew(sdk_channel *c) {
  if (c->len > 0u && c->now.kind == NOTICE_CURRENT && wall_s() >= c->now.issued + (c->now.expires - c->now.issued) / 2u) {
    (void)speak(c, c->now);
  }
}

/* Doing what a notice says */

/* Whether the object is here and is the one the notice names. An end names none and means whichever is here. */
static int is_named(sdk_channel *c, const char *object, const char *root) {
  sdk_object *o = object[0] != '\0' ? sdk_object_find(c->session, object) : NULL;

  if (o == NULL) {
    return 0;
  }

  pthread_mutex_lock(&o->lock);

  int same = root[0] == '\0' || strcmp(o->link.root_hex, root) == 0;

  pthread_mutex_unlock(&o->lock);
  sdk_object_release(o);

  return same;
}

static int32_t bring(sdk_channel *c, const notice *n, const char *folder, char id[PUDN_SDK_ID_BYTES], int *brought) {
  pudn_parsed_uri link;
  char terms[65];

  memset(&link, 0, sizeof(link));
  snprintf(link.object_id, sizeof(link.object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, n->root);
  memcpy(link.root_hex, n->root, sizeof(n->root));
  memcpy(link.meta_hex, n->meta, sizeof(n->meta));
  snprintf(link.name, sizeof(link.name), "%s", n->name);
  sdk_terms(n->name, n->bytes, n->files, terms);

  sdk_object *here = sdk_object_find(c->session, link.object_id);

  *brought = here == NULL;

  int32_t rc = sdk_session_take(c->session, &link, folder, terms, id);

  if (here != NULL) {
    sdk_object_release(here);
  }

  sdk_object *o = rc == PUDN_SDK_OK ? sdk_object_find(c->session, id) : NULL;

  if (o != NULL) {
    sdk_object_share_ways(c->place, o); /* Who told us of it most likely has it */
    sdk_object_release(o);
  }

  return rc;
}

/* The files are touched without the lock, and only a notice that still stands is marked as done */
static int settle_next(pudn_session *s) {
  sdk_channels *all = s->channels;
  char id[PUDN_SDK_ID_BYTES] = "";
  int brought = 0;
  int32_t rc = PUDN_SDK_OK;

  pthread_mutex_lock(&all->lock);

  sdk_channel *c = all->list;

  while (c != NULL && !c->unsettled) {
    c = c->next;
  }

  if (c == NULL) {
    pthread_mutex_unlock(&all->lock);

    return 0;
  }

  c->refs++;
  c->unsettled = 0;

  notice n = c->now;
  int large = !c->fetch && c->most_bytes != 0u && n.bytes > c->most_bytes;
  int take = c->len > 0u && !is_outrun(c) && !c->owns && n.kind == NOTICE_CURRENT && (c->get || c->fetch);
  int stop = c->len > 0u && n.kind != NOTICE_CURRENT && c->brought && !c->stopped;
  int resume = c->len > 0u && n.kind == NOTICE_CURRENT && c->stopped;
  char *folder = c->folder != NULL ? sdk_strdup(c->folder) : NULL;
  int ok = c->folder == NULL || folder != NULL;

  memcpy(id, c->object, sizeof(id));
  pthread_mutex_unlock(&all->lock);
  stop = stop && is_named(c, id, n.root) && pudn_session_pause(s, id) == PUDN_SDK_OK;

  if (resume && is_named(c, id, n.root)) {
    (void)pudn_session_resume(s, id);
  }

  if (take && !large) {
    rc = ok ? bring(c, &n, folder, id, &brought) : PUDN_SDK_ERR_OOM;
  }

  free(folder);
  pthread_mutex_lock(&all->lock);

  if (stop || resume) {
    c->stopped = stop;
    all->dirty = 1;
  }

  /* Kept also when another notice of the same object came meanwhile, which the next pass carries out */
  if (take && !large && rc == PUDN_SDK_OK && (c->now.root[0] == '\0' || strcmp(c->now.root, n.root) == 0)) {
    int again = strcmp(c->object, id) == 0; /* Told once more of what it brought before */

    memcpy(c->object, id, sizeof(c->object));
    c->brought = brought || (again && c->brought);
    all->dirty = 1;
  }

  if (take && c->now.number == n.number && c->now.kind == n.kind) {
    snprintf(c->error, sizeof(c->error), "%s", large ? "It is larger than agreed." : rc != PUDN_SDK_OK ? "It could not be taken." : "");
    c->fetch = 0;
    all->dirty = 1;
  }

  pthread_mutex_unlock(&all->lock);
  release(c);

  return 1;
}

static void settle(pudn_session *s) {
  pthread_mutex_lock(&s->channels->settle_lock);

  while (!atomic_load(&s->stopping) && settle_next(s)) {
  }

  pthread_mutex_unlock(&s->channels->settle_lock);
}

/* JSON told to the person here */

static const char *state_of(const sdk_channel *c) {
  static const label KINDS[] = { { NOTICE_CURRENT, "current" }, { NOTICE_WITHDRAWN, "withdrawn" }, { NOTICE_ENDED, "ended" } };

  if (c->len == 0u) {
    return c->pending[0] != '\0' ? "preparing" : c->owns ? "empty" : "seeking";
  }

  return c->now.kind == NOTICE_CURRENT && (wall_s() >= c->now.expires || is_outrun(c)) ? "stale" : NAME_OF(KINDS, c->now.kind);
}

/* A link knows how far the channel is, so that nobody can be shown less than that */
static void put_link(pudn_buf *b, const sdk_channel *c) {
  pudn_parsed_uri ways = c->hints;
  pudn_buf link = { NULL, 0u, 0u, 0 };

  if (c->owns) {
    sdk_object_ways(c->place, &ways);
  }

  snprintf(ways.name, sizeof(ways.name), "%s", c->label);
  pudn_buf_printf(&link, "pudn://%s%s", CHANNEL_LINK, c->key);

  const char *sep = "?";

  if (c->len > 0u) {
    pudn_buf_printf(&link, "?at=%llu", (unsigned long long)c->now.number);
    sep = "&";
  }

  sdk_invite_hints(&ways, sep, &link);
  put_text(b, "link", link.failed ? "" : link.data);
  pudn_buf_free(&link);
}

static void put_wants(pudn_buf *b, const sdk_channel *c) {
  put_flag(b, "get", c->get);
  put_u64(b, "mostBytes", c->most_bytes);
  put_text(b, "downloadDir", c->folder);
  put_text(b, "object", c->object);
  put_u64(b, "checked", c->checked);
  put_flag(b, "conflict", c->conflict);
}

static void put_channel(pudn_buf *b, const sdk_channel *c) {
  pudn_buf_printf(b, "{\"key\":\"%s\",\"own\":%s,\"state\":\"%s\"", c->key, c->owns ? "true" : "false", state_of(c));
  put_text(b, "name", c->label);
  put_link(b, c);
  put_wants(b, c);

  if (c->len > 0u) {
    put_u64(b, "number", c->now.number);
    put_u64(b, "issued", c->now.issued);
    put_u64(b, "expires", c->now.expires);
  }

  if (c->len > 0u && c->now.root[0] != '\0') {
    pudn_buf_printf(b, ",\"objectId\":\"%s%s\"", PUDN_OBJECT_ID_PREFIX, c->now.root);
  }

  if (c->len > 0u && c->now.kind == NOTICE_CURRENT) {
    char title[sizeof(c->now.name)];

    sdk_text_clean(title, sizeof(title), c->now.name, 0);
    put_text(b, "title", title);
    put_u64(b, "bytes", c->now.bytes);
    put_u64(b, "files", c->now.files);
  }

  put_text(b, "pending", c->pending);
  put_text(b, "error", c->error);
  pudn_buf_text(b, "}");
}

int32_t pudn_session_channels_json(pudn_session *s, char **out) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  if (s == NULL || out == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  pthread_mutex_lock(&s->channels->lock);
  pudn_buf_text(&b, "{\"channels\":[");

  for (const sdk_channel *c = s->channels->list; c != NULL; c = c->next) {
    put_channel(&b, c);
    pudn_buf_text(&b, c->next != NULL ? "," : "");
  }

  pudn_buf_text(&b, "]}");
  pthread_mutex_unlock(&s->channels->lock);

  return take_text(&b, out);
}

/* On disk */

static void save(pudn_session *s) {
  sdk_channels *all = s->channels;
  pudn_buf b = { NULL, 0u, 0u, 0 };

  pthread_mutex_lock(&all->save_lock); /* Or an older list could be written over a newer one */
  pthread_mutex_lock(&all->lock);

  if (!all->dirty) {
    pthread_mutex_unlock(&all->lock);
    pthread_mutex_unlock(&all->save_lock);

    return;
  }

  all->dirty = 0;
  pudn_buf_text(&b, "{\"version\":1,\"channels\":[");

  for (const sdk_channel *c = all->list; c != NULL; c = c->next) {
    pudn_buf_printf(&b, "{\"key\":\"%s\",\"seed\":\"", c->key);
    put_hex(&b, c->seed, c->owns ? sizeof(c->seed) : 0u);
    pudn_buf_text(&b, "\",\"notice\":\"");
    put_hex(&b, c->bytes, c->len);
    pudn_buf_text(&b, "\"");
    put_text(&b, "name", c->label);
    put_u64(&b, "lifetime", c->lifetime);
    put_u64(&b, "floor", c->floor);
    put_wants(&b, c);
    put_flag(&b, "fetch", c->fetch);
    put_flag(&b, "brought", c->brought);
    put_flag(&b, "stopped", c->stopped);
    put_flag(&b, "unsettled", c->unsettled);
    put_text(&b, "pending", c->pending);
    put_flag(&b, "pendingBrought", c->pending_brought);
    put_list(&b, "peers", c->hints.peers, c->hints.peer_count);
    put_list(&b, "relays", c->hints.relays, c->hints.relay_count);
    pudn_buf_text(&b, c->next != NULL ? "}," : "}");
  }

  pudn_buf_text(&b, "]}");
  pthread_mutex_unlock(&all->lock);

  char *path = sdk_join(s->state_dir, CHANNEL_FILE);

  if (path == NULL || b.failed || pudn_write_file_atomic(path, b.data, b.len, 0600u) != PUDN_PLAYER_OK) {
    pthread_mutex_lock(&all->lock);
    all->dirty = 1;
    pthread_mutex_unlock(&all->lock);
  }

  pthread_mutex_unlock(&all->save_lock);
  free(path);

  if (b.data != NULL) {
    wipe(b.data, b.len);
  }

  pudn_buf_free(&b);
}

/* Not on the list yet. The caller fills in the rest. */
static sdk_channel *new_channel(pudn_session *s, const char *key) {
  char root[65];
  sdk_channel *c = (sdk_channel *)calloc(1u, sizeof(*c));

  if (c == NULL || !notice_place(key, root) || sdk_random(c->mark, sizeof(c->mark)) != PUDN_SDK_OK ||
      (c->place = sdk_place_open(s, root, PLACE_THEIRS)) == NULL) {
    free(c);

    return NULL;
  }

  c->session = s;
  c->refs = 1u;
  c->lifetime = LIFETIME_S;
  memcpy(c->key, key, sizeof(c->key));

  return c;
}

static void meet_at(sdk_channel *c, const pudn_parsed_uri *hints) {
  sdk_finder_meet(c->session, hints, 0);
  sdk_object_add_hints(c->place, hints);

  /* Without a relay of our own we pass it on where it was found */
  for (uint32_t i = 0u; i < hints->relay_count; ++i) {
    sdk_object_lend(c->place, hints->relays[i], 0);
  }
}

static void copy_id(char out[PUDN_SDK_ID_BYTES], const char *text) {
  snprintf(out, PUDN_SDK_ID_BYTES, "%s", text != NULL ? text : "");
}

/* A notice from the disk is judged like one from anybody else */
static void restore(pudn_session *s, const asked *a) {
  const char *key = text_in(a, "key");
  const char *held = text_in(a, "notice");
  uint8_t bytes[NOTICE_MOST_BYTES];
  sdk_channel *c = key != NULL && strlen(key) == 64u && pudn_is_digest_hex(key, 64u) && find_channel(s->channels, key) == NULL ? new_channel(s, key) : NULL;

  if (c == NULL) {
    return;
  }

  c->owns = take_hex(text_in(a, "seed"), c->seed, sizeof(c->seed)) == sizeof(c->seed);

  uint64_t lifetime = number_in(a, "lifetime", LIFETIME_S);

  c->lifetime = lifetime >= SHORTEST_S && lifetime <= NOTICE_LONGEST_S ? (uint32_t)lifetime : LIFETIME_S;
  c->get = flag_in(a, "get");
  c->most_bytes = number_in(a, "mostBytes", 0u);
  c->checked = number_in(a, "checked", 0u);
  c->conflict = flag_in(a, "conflict");
  (void)copy_optional(&c->folder, text_in(a, "downloadDir"));
  sdk_text_clean(c->label, sizeof(c->label), text_in(a, "name"), 0);
  (void)hear(c, bytes, take_hex(held, bytes, sizeof(bytes)));
  c->floor = number_in(a, "floor", 0u);
  c->unsettled = flag_in(a, "unsettled");
  c->fetch = flag_in(a, "fetch");
  c->brought = flag_in(a, "brought");
  c->stopped = flag_in(a, "stopped");
  c->pending_brought = flag_in(a, "pendingBrought");
  copy_id(c->object, text_in(a, "object"));
  copy_id(c->pending, text_in(a, "pending"));

  if (c->owns) {
    sdk_place_share(c->place);
  }

  c->hints.peer_count = relays_in(a, "peers", c->hints.peers);
  c->hints.relay_count = relays_in(a, "relays", c->hints.relays);
  meet_at(c, &c->hints);

  sdk_channel **last = &s->channels->list;

  while (*last != NULL) {
    last = &(*last)->next;
  }

  *last = c;
}

/* Runs before any session thread starts and after the objects are back */
int32_t sdk_channels_open(pudn_session *s) {
  size_t len = 0u;

  s->channels = (sdk_channels *)calloc(1u, sizeof(*s->channels));

  char *path = sdk_join(s->state_dir, CHANNEL_FILE);

  if (s->channels == NULL || path == NULL) {
    free(path);
    free(s->channels);
    s->channels = NULL;

    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_init(&s->channels->lock, NULL);
  pthread_mutex_init(&s->channels->save_lock, NULL);
  pthread_mutex_init(&s->channels->settle_lock, NULL);

  char *text = read_file(path, CHANNEL_FILE_BYTES, &len);
  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, len) : NULL;

  if (doc == NULL && access(path, F_OK) == 0) {
    char *aside = sdk_join(s->state_dir, CHANNEL_FILE ".damaged"); /* It may hold the only copy of a key */

    (void)(aside != NULL && rename(path, aside) == 0);
    free(aside);
  }

  asked file = { s, doc, doc != NULL ? pudn_json_root(doc) : NULL };
  uint32_t count = 0u;

  for (const pudn_json_node *n = doc != NULL ? list_in(&file, "channels") : NULL; n != NULL && count < CHANNEL_MOST; n = pudn_json_next(doc, n)) {
    asked one = { s, doc, n };

    if (n->kind == PUDN_JSON_OBJECT) {
      restore(s, &one);
      ++count;
    }
  }

  s->channels->dirty = 0;
  pudn_json_free(doc);

  if (text != NULL) {
    wipe(text, len);
  }

  free(text);
  free(path);

  return PUDN_SDK_OK;
}

/* After every thread of the session is gone */
void sdk_channels_close(pudn_session *s) {
  sdk_channels *all = s->channels;

  if (all == NULL) {
    return;
  }

  save(s);

  while (all->list != NULL) {
    sdk_channel *c = all->list;

    all->list = c->next;
    release(c);
  }

  pthread_mutex_destroy(&all->save_lock);
  pthread_mutex_destroy(&all->settle_lock);
  pthread_mutex_destroy(&all->lock);
  free(all);
  s->channels = NULL;
}

/* What is said is on disk before anybody is visited with it */
void sdk_channels_tick(pudn_session *s) {
  pthread_mutex_lock(&s->channels->lock);

  for (sdk_channel *c = s->channels->list; c != NULL; c = c->next) {
    if (c->owns && c->pending[0] != '\0') {
      name_pending(c);
    } else if (c->owns) {
      renew(c);
    }
  }

  pthread_mutex_unlock(&s->channels->lock);
  settle(s);
  save(s);
  visit_others(s);
}

/* Requests */

static int32_t tell_channel(sdk_channel *c, char **out) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  pthread_mutex_lock(&c->session->channels->lock);
  put_channel(&b, c);
  pthread_mutex_unlock(&c->session->channels->lock);

  return take_text(&b, out);
}

/* The channel a request names, held until released */
static sdk_channel *asked_channel(const asked *a) {
  const char *key = text_in(a, "channel");

  pthread_mutex_lock(&a->session->channels->lock);

  sdk_channel *c = key != NULL ? find_channel(a->session->channels, key) : NULL;

  if (c != NULL) {
    c->refs++;
  }

  pthread_mutex_unlock(&a->session->channels->lock);

  return c;
}

/* Tells how it went and lets go of the channel */
static int32_t finish(sdk_channel *c, int32_t rc, char **out) {
  rc = rc == PUDN_SDK_OK ? tell_channel(c, out) : rc;
  release(c);

  return rc;
}

/* An object of this session, or a file that becomes one now. Neither is fine too. */
static int32_t read_object(const asked *a, char id[PUDN_SDK_ID_BYTES], int *brought) {
  const char *object = text_in(a, "object");
  const char *path = text_in(a, "path");

  id[0] = '\0';
  *brought = 0;

  if (object != NULL && path != NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  if (path != NULL) {
    const pudn_add_options options = { NULL, 0u, 0, NULL, 0, sdk_location_asked(a->doc, a->root) };
    uint32_t before = 0u;
    uint32_t after = 0u;

    sdk_object_snapshot_free(sdk_object_snapshot(a->session, &before), before);

    int32_t rc = pudn_session_add_path(a->session, path, &options, id);

    sdk_object_snapshot_free(sdk_object_snapshot(a->session, &after), after);
    *brought = after > before;

    return rc;
  }

  sdk_object *o = object != NULL ? sdk_object_find(a->session, object) : NULL;

  if (o == NULL) {
    return object != NULL ? PUDN_SDK_ERR_NOT_FOUND : PUDN_SDK_OK;
  }

  copy_id(id, o->id);
  sdk_object_release(o);

  return PUDN_SDK_OK;
}

/* A limit that cannot be read must not become no limit */
static int32_t read_wants(const asked *a, sdk_channel *c) {
  const char *folder = text_in(a, "downloadDir");
  uint64_t most = c->most_bytes;
  char *copy = NULL;

  if ((pudn_json_get(a->doc, a->root, "mostBytes") != NULL && pudn_json_u64(a->doc, a->root, "mostBytes", &most) != PUDN_PLAYER_OK) ||
      (folder != NULL && folder[0] != '\0' && folder[0] != '/')) {
    return PUDN_SDK_ERR_ARG;
  }

  if (folder != NULL && copy_optional(&copy, folder) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_OOM;
  }

  if (folder != NULL) {
    free(c->folder);
    c->folder = copy;
  }

  c->most_bytes = most;
  c->get = pudn_json_bool(a->doc, a->root, "get", c->get);
  c->unsettled = 1;

  return PUDN_SDK_OK;
}

static int32_t enlist(sdk_channel *c) {
  sdk_channels *all = c->session->channels;
  uint32_t count = 0u;

  pthread_mutex_lock(&all->lock);

  for (const sdk_channel *o = all->list; o != NULL; o = o->next) {
    ++count;
  }

  int32_t rc = count >= CHANNEL_MOST ? PUDN_SDK_ERR_LIMIT : find_channel(all, c->key) != NULL ? PUDN_SDK_ERR_BUSY : PUDN_SDK_OK;

  if (rc == PUDN_SDK_OK) {
    c->refs++;
    c->next = all->list;
    all->list = c;
    all->dirty = 1;
  }

  pthread_mutex_unlock(&all->lock);

  return rc;
}

static int32_t read_lifetime(const asked *a, uint32_t *out) {
  uint64_t lifetime = *out;

  if (pudn_json_get(a->doc, a->root, "lifetime") != NULL && pudn_json_u64(a->doc, a->root, "lifetime", &lifetime) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  if (lifetime < SHORTEST_S || lifetime > NOTICE_LONGEST_S) {
    return PUDN_SDK_ERR_ARG;
  }

  *out = (uint32_t)lifetime;

  return PUDN_SDK_OK;
}

/* A new key, or one that was kept elsewhere */
static int32_t read_seed(const asked *a, uint8_t seed[32], char key[65]) {
  const char *kept = text_in(a, "secret");
  uint8_t public_key[32];
  int32_t rc = kept == NULL ? sdk_random(seed, 32u) : take_hex(kept, seed, 32u) == 32u ? PUDN_SDK_OK : PUDN_SDK_ERR_ARG;

  if (rc == PUDN_SDK_OK && pudn_accel_ed25519_pubkey_raw(public_key, seed) != 0) {
    rc = PUDN_SDK_ERR_ARG;
  }

  for (size_t i = 0u; rc == PUDN_SDK_OK && i < sizeof(public_key); ++i) {
    snprintf(key + 2u * i, 3u, "%02x", public_key[i]);
  }

  return rc;
}

static int32_t ask_open(const asked *a, char **out) {
  uint8_t seed[32];
  char key[65] = "";
  char id[PUDN_SDK_ID_BYTES];
  uint32_t lifetime = LIFETIME_S;
  int brought = 0;
  int32_t rc = read_lifetime(a, &lifetime);

  rc = rc == PUDN_SDK_OK ? read_seed(a, seed, key) : rc;
  rc = rc == PUDN_SDK_OK ? read_object(a, id, &brought) : rc;

  sdk_channel *c = rc == PUDN_SDK_OK ? new_channel(a->session, key) : NULL;

  if (c == NULL) {
    wipe(seed, sizeof(seed));

    return rc != PUDN_SDK_OK ? rc : PUDN_SDK_ERR_OOM;
  }

  c->owns = 1;
  memcpy(c->seed, seed, sizeof(seed));
  wipe(seed, sizeof(seed));
  c->lifetime = lifetime;
  sdk_text_clean(c->label, sizeof(c->label), text_in(a, "name"), 0);
  memcpy(c->pending, id, sizeof(id));
  c->pending_brought = brought;
  sdk_place_share(c->place);

  return finish(c, enlist(c), out);
}

static int32_t ask_publish(const asked *a, char **out) {
  char id[PUDN_SDK_ID_BYTES];
  int brought = 0;
  sdk_channel *c = asked_channel(a);

  if (c == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  uint32_t lifetime = c->lifetime;

  pthread_mutex_lock(&a->session->channels->lock);

  int over = c->len > 0u && c->now.kind == NOTICE_ENDED;
  int owns = c->owns;

  pthread_mutex_unlock(&a->session->channels->lock);

  int32_t rc = !owns ? PUDN_SDK_ERR_ARG : over ? PUDN_SDK_ERR_CANCELLED : read_lifetime(a, &lifetime);

  rc = rc == PUDN_SDK_OK ? read_object(a, id, &brought) : rc;

  if (rc == PUDN_SDK_OK && id[0] == '\0') {
    rc = PUDN_SDK_ERR_ARG;
  }

  if (rc == PUDN_SDK_OK) {
    pthread_mutex_lock(&a->session->channels->lock);
    c->lifetime = lifetime;

    if (text_in(a, "name") != NULL) {
      sdk_text_clean(c->label, sizeof(c->label), text_in(a, "name"), 0);
    }

    c->pending_brought = brought || (strcmp(c->object, id) == 0 && c->brought);
    memcpy(c->pending, id, sizeof(id));
    c->error[0] = '\0';
    a->session->channels->dirty = 1;
    pthread_mutex_unlock(&a->session->channels->lock);
  }

  return finish(c, rc, out);
}

static int32_t say(const asked *a, notice_kind kind, char **out) {
  notice n = { .kind = kind };
  sdk_channel *c = asked_channel(a);

  if (c == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&a->session->channels->lock);

  int withdraws = kind == NOTICE_WITHDRAWN;
  int32_t rc = withdraws && (c->len == 0u || c->now.kind != NOTICE_CURRENT) ? PUDN_SDK_ERR_NOT_FOUND : PUDN_SDK_OK;

  if (withdraws) {
    memcpy(n.root, c->now.root, sizeof(n.root));
  }

  rc = rc == PUDN_SDK_OK ? speak(c, n) : rc;

  if (rc == PUDN_SDK_OK) {
    c->pending[0] = '\0';
  }

  pthread_mutex_unlock(&a->session->channels->lock);

  /* Once we say it is taken back, nobody gets it here any more */
  settle(a->session);

  return finish(c, rc, out);
}

static int32_t ask_withdraw(const asked *a, char **out) { return say(a, NOTICE_WITHDRAWN, out); }

static int32_t ask_end(const asked *a, char **out) { return say(a, NOTICE_ENDED, out); }

/* Only a digest and a number, so that nothing else can pass for a link of a channel */
int32_t sdk_channel_link_read(const char *text, char key[65], sdk_invite *hints) {
  const char *mark = text != NULL ? strstr(text, CHANNEL_LINK) : NULL;
  const char *p = mark != NULL ? mark + sizeof(CHANNEL_LINK) - 1u : NULL;

  if (p == NULL || strlen(p) < 64u || !pudn_is_digest_hex(p, 64u) || (p[64] != '\0' && strchr("?# \t\r\n", p[64]) == NULL)) {
    return PUDN_SDK_ERR_ARG;
  }

  memcpy(key, p, 64u);
  key[64] = '\0';
  memset(hints, 0, sizeof(*hints));
  sdk_invite_items(p + 64, hints);

  return PUDN_SDK_OK;
}

/* Another link to a channel that is known adds ways to it, and may know of a newer notice */
static int32_t ask_follow(const asked *a, char **out) {
  char key[65];
  sdk_invite link;
  int32_t rc = sdk_channel_link_read(text_in(a, "link"), key, &link);

  if (rc != PUDN_SDK_OK) {
    return rc;
  }

  pthread_mutex_lock(&a->session->channels->lock);

  sdk_channel *c = find_channel(a->session->channels, key);

  if (c != NULL) {
    c->refs++;
    c->check_at = 0u;

    if (link.hints.peer_count + link.hints.relay_count > 0u) {
      c->hints = link.hints;
    }

    if (!c->owns && link.at > c->floor && link.at <= wall_ms() + CLOCKS_APART_MS) {
      c->floor = link.at;
    }

    rc = read_wants(a, c);
    a->session->channels->dirty = 1;
  }

  pthread_mutex_unlock(&a->session->channels->lock);

  if (c == NULL) {
    c = new_channel(a->session, key);

    if (c == NULL) {
      return PUDN_SDK_ERR_OOM;
    }

    c->get = 1;
    c->floor = link.at <= NOTICE_MOST_NUMBER ? link.at : 0u;
    c->hints = link.hints;
    sdk_text_clean(c->label, sizeof(c->label), link.hints.name, 0);
    rc = read_wants(a, c);
    rc = rc == PUDN_SDK_OK ? enlist(c) : rc;
  }

  if (rc == PUDN_SDK_OK) {
    meet_at(c, &link.hints);
  }

  return finish(c, rc, out);
}

static int32_t change(const asked *a, int fetch, char **out) {
  sdk_channel *c = asked_channel(a);

  if (c == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&a->session->channels->lock);

  int32_t rc = c->owns ? PUDN_SDK_ERR_ARG : read_wants(a, c);

  rc = rc == PUDN_SDK_OK && fetch && (c->len == 0u || c->now.kind != NOTICE_CURRENT) ? PUDN_SDK_ERR_NOT_FOUND : rc;
  c->fetch = rc == PUDN_SDK_OK && (fetch || c->fetch);
  a->session->channels->dirty = 1;
  pthread_mutex_unlock(&a->session->channels->lock);

  return finish(c, rc, out);
}

static int32_t ask_change(const asked *a, char **out) { return change(a, 0, out); }

static int32_t ask_fetch(const asked *a, char **out) { return change(a, 1, out); }

static int32_t ask_check(const asked *a, char **out) {
  sdk_channel *c = asked_channel(a);

  if (c == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&a->session->channels->lock);
  c->check_at = 0u;
  pthread_mutex_unlock(&a->session->channels->lock);

  return finish(c, PUDN_SDK_OK, out);
}

/* The only answer that holds the key, and only for who asks for it */
static int32_t ask_secret(const asked *a, char **out) {
  sdk_channel *c = asked_channel(a);
  pudn_buf b = { NULL, 0u, 0u, 0 };

  if (c == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int owns = c->owns;

  if (owns) {
    pudn_buf_text(&b, "{\"secret\":\"");
    put_hex(&b, c->seed, sizeof(c->seed));
    pudn_buf_text(&b, "\"}");
  }

  release(c);

  return owns ? take_text(&b, out) : PUDN_SDK_ERR_ARG;
}

/* A key that is lost cannot even end its channel, so losing it has to be meant */
static int32_t ask_forget(const asked *a, char **out) {
  sdk_channels *all = a->session->channels;
  const char *key = text_in(a, "channel");
  int32_t rc = PUDN_SDK_ERR_NOT_FOUND;

  pthread_mutex_lock(&all->lock);

  sdk_channel **p = &all->list;

  while (*p != NULL && (key == NULL || strcmp((*p)->key, key) != 0)) {
    p = &(*p)->next;
  }

  sdk_channel *gone = *p;

  if (gone != NULL && gone->owns && !(gone->len > 0u && gone->now.kind == NOTICE_ENDED) && !flag_in(a, "loseKey")) {
    gone = NULL;
    rc = PUDN_SDK_ERR_BUSY;
  }

  if (gone != NULL) {
    *p = gone->next;
    all->dirty = 1;
    rc = PUDN_SDK_OK;
  }

  pthread_mutex_unlock(&all->lock);

  if (gone != NULL) {
    sdk_place_close(gone->place);
    release(gone);
  }

  return tell_ok(rc, out);
}

typedef struct {
  const char *name;
  int32_t (*run)(const asked *a, char **out);
} channel_action;

static const channel_action ACTIONS[] = {
  { "open", ask_open }, { "publish", ask_publish }, { "withdraw", ask_withdraw }, { "end", ask_end }, { "secret", ask_secret },
  { "follow", ask_follow }, { "change", ask_change }, { "fetch", ask_fetch }, { "check", ask_check }, { "forget", ask_forget }
};

/*
 * NAME
 *      pudn_session_channel - a link whose object may change
 *
 * SYNOPSIS
 *      int32_t pudn_session_channel(pudn_session *session, const char *action,
 *                                   const char *request, char **out);
 *
 * DESCRIPTION
 *      The request is a JSON object, and so is the answer. The owner opens a
 *      channel, publishes objects on it, withdraws the current one, or ends the
 *      channel for good. Others follow its link, change what they take, fetch
 *      the current object once, check for news now, or forget the channel.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK, PUDN_SDK_ERR_NOT_FOUND for a channel or object that
 *      is not here, PUDN_SDK_ERR_CANCELLED for one that ended, or
 *      PUDN_SDK_ERR_BUSY when its key is here already or would be lost.
 */
int32_t pudn_session_channel(pudn_session *s, const char *action, const char *request, char **out) {
  int32_t rc = PUDN_SDK_ERR_ARG;

  if (s == NULL || action == NULL || request == NULL || out == NULL) {
    return rc;
  }

  *out = NULL;

  pudn_json_doc *doc = pudn_json_parse(request, strlen(request));
  asked a = { s, doc, doc != NULL ? pudn_json_root(doc) : NULL };

  if (doc != NULL && a.root->kind == PUDN_JSON_OBJECT) {
    for (size_t i = 0u; i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); ++i) {
      if (strcmp(ACTIONS[i].name, action) == 0) {
        rc = ACTIONS[i].run(&a, out);
        save(s); /* A key that was made is kept before anybody hears of it */
      }
    }
  }

  pudn_json_free(doc);

  return rc;
}
