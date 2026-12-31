/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The public face of the engine: opens and closes sessions, adds and controls
 * objects, and runs the periodic work.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"

#define MIN_LIMIT_BYTES 32768u /* Slower than this and healthy peers look dead */
#define RATE_MS 1000u
#define NODES_MS 60000u

typedef struct {
  int32_t code;
  const char *text;
} error_label;

static const error_label ERROR_LABELS[] = {
  { PUDN_SDK_OK, "ok" },
  { PUDN_SDK_ERR_ARG, "The input is not valid." },
  { PUDN_SDK_ERR_IO, "A file could not be read or written." },
  { PUDN_SDK_ERR_INTEGRITY, "The data does not match its digest." },
  { PUDN_SDK_ERR_NET, "No peer could provide the data." },
  { PUDN_SDK_ERR_OOM, "Out of memory." },
  { PUDN_SDK_ERR_CANCELLED, "The operation was cancelled." },
  { PUDN_SDK_ERR_NOT_FOUND, "There is no such object, or it is not ready yet." },
  { PUDN_SDK_ERR_BUSY, "Another process is using this state folder." },
  { PUDN_SDK_ERR_LIMIT, "The session holds as many objects as it can." }
};

int32_t pudn_sdk_abi_version(void) {
  return PUDN_SDK_ABI_VERSION;
}

const char *pudn_sdk_error_text(int32_t code) {
  for (size_t i = 0u; i < sizeof(ERROR_LABELS) / sizeof(ERROR_LABELS[0]); ++i) {
    if (ERROR_LABELS[i].code == code) {
      return ERROR_LABELS[i].text;
    }
  }

  return "Unknown error.";
}

void pudn_sdk_free(void *memory) {
  free(memory);
}

/* Start a detached thread that the session waits for when it closes */
int sdk_session_spawn(pudn_session *s, void *(*entry)(void *), void *arg) {
  pthread_t thread;

  pthread_mutex_lock(&s->lock);
  s->threads++;
  pthread_mutex_unlock(&s->lock);

  if (pthread_create(&thread, NULL, entry, arg) != 0) {
    sdk_session_thread_done(s);

    return 0;
  }

  pthread_detach(thread);

  return 1;
}

void sdk_session_thread_done(pudn_session *s) {
  pthread_mutex_lock(&s->lock);
  s->threads--;
  pthread_cond_broadcast(&s->idle);
  pthread_mutex_unlock(&s->lock);
}

/* Whether it was shared for as long as its goal asks. The object is locked. */
static int meets_goal(sdk_object *o, const sdk_goal *usual, uint64_t elapsed) {
  const sdk_goal *goal = o->has_goal ? &o->goal : usual;

  if (o->state != PUDN_STATE_SEEDING || o->paused) {
    return 0;
  }

  o->shared_ms += elapsed;

  if (o->goal_met || (!o->has_goal && !o->owned)) {
    return 0;
  }

  int given = goal->ratio > 0u && o->desc->total_bytes > 0u && o->uploaded / o->desc->total_bytes * 100u + o->uploaded % o->desc->total_bytes * 100u / o->desc->total_bytes >= goal->ratio;

  o->goal_met = given || (goal->seconds > 0u && o->shared_ms / 1000u >= goal->seconds);

  return o->goal_met;
}

static void measure_rates(pudn_session *s, uint64_t elapsed) {
  uint32_t count = 0u;
  sdk_object **list = sdk_object_snapshot(s, &count);

  pthread_mutex_lock(&s->pace_lock);

  sdk_goal usual = s->goal;

  pthread_mutex_unlock(&s->pace_lock);

  for (uint32_t i = 0u; i < count; ++i) {
    sdk_object *o = list[i];

    pthread_mutex_lock(&o->lock);

    /* Averaged with the last value so the number is readable */
    o->down_rate = (o->down_rate + (o->downloaded - o->last_down) * 1000u / elapsed) / 2u;
    o->up_rate = (o->up_rate + (o->uploaded - o->last_up) * 1000u / elapsed) / 2u;
    o->last_down = o->downloaded;
    o->last_up = o->uploaded;

    int rests = meets_goal(o, &usual, elapsed);

    pthread_mutex_unlock(&o->lock);

    if (rests) {
      (void)pudn_session_pause(s, o->id);
    }
  }

  sdk_object_snapshot_free(list, count);
}

static void *housekeeping_main(void *arg) {
  pudn_session *s = (pudn_session *)arg;
  uint64_t rated = sdk_now_ms();
  uint64_t announced = 0u;
  uint64_t saved = rated;
  uint64_t noted = rated;

  while (!atomic_load(&s->stopping)) {
    uint64_t now = sdk_now_ms();

    if (now - rated >= RATE_MS) {
      measure_rates(s, now - rated);
      sdk_queue_tick(s, now);
      rated = now;
    }

    if (!s->no_discovery && !s->local_only && now - announced >= SDK_ANNOUNCE_MS) {
      sdk_peer_announce(s);
      announced = now;
    }

    sdk_drops_tick(s);
    sdk_channels_tick(s);
    (void)sdk_peer_attend(s);
    sdk_courier_tick(s, now);

    if (now - noted >= NODES_MS) {
      sdk_finder_save(s);
      noted = now;
    }

    if (atomic_load(&s->dirty) && now - saved >= SDK_SAVE_MS) {
      (void)sdk_persist_save(s);
      saved = now;
    }

    usleep(SDK_TICK_MS * 1000);
  }

  sdk_session_thread_done(s);

  return NULL;
}

static int32_t open_folders(pudn_session *s) {
  struct stat st;

  if (stat(s->state_dir, &st) != 0) {
    char *parent = sdk_strdup(s->state_dir);
    char *slash = parent != NULL ? strrchr(parent, '/') : NULL;

    if (slash != NULL && slash != parent) {
      *slash = '\0';
      (void)sdk_make_folder(parent);
    }

    free(parent);

    if (mkdir(s->state_dir, 0700) != 0 && errno != EEXIST) {
      return PUDN_SDK_ERR_IO;
    }
  }

  char *folder = sdk_join(s->state_dir, "descriptors");
  int ok = folder != NULL && (mkdir(folder, 0700) == 0 || errno == EEXIST);

  free(folder);

  char *lock = sdk_join(s->state_dir, "lock");

  s->lock_fd = ok && lock != NULL ? open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600) : -1;
  free(lock);

  if (s->lock_fd < 0) {
    return PUDN_SDK_ERR_IO;
  }

  return flock(s->lock_fd, LOCK_EX | LOCK_NB) == 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_BUSY;
}

static int32_t copy_endpoint(const char *text, char out[PUDN_NET_ENDPOINT_BYTES]) {
  pudn_endpoint ep;

  if (text == NULL || text[0] == '\0') {
    return PUDN_SDK_OK;
  }

  if (pudn_endpoint_parse(text, &ep) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  pudn_endpoint_format(&ep, out);

  return PUDN_SDK_OK;
}

/* Relays between commas, as many as a link can name */
static int32_t copy_relays(pudn_session *s, const char *list) {
  for (const char *p = list; p != NULL && *p != '\0';) {
    char text[PUDN_NET_ENDPOINT_BYTES];
    size_t len = strcspn(p, ", ");

    if (len > 0u) {
      if (len >= sizeof(text) || s->own_relays == PUDN_URI_MAX_RELAYS) {
        return PUDN_SDK_ERR_ARG;
      }

      memcpy(text, p, len);
      text[len] = '\0';

      int32_t rc = copy_endpoint(text, s->relays[s->own_relays]);

      if (rc != PUDN_SDK_OK) {
        return rc;
      }

      s->relay_count = ++s->own_relays;
    }

    p += len + (p[len] != '\0' ? 1u : 0u);
  }

  return PUDN_SDK_OK;
}

static int32_t open_ports(pudn_session *s, const pudn_session_options *options) {
  s->peer_fd = s->local_only ? pudn_peer_listen(options->peer_port, &s->peer_port) : pudn_net_listen_any(options->peer_port, &s->peer_port);
  s->gateway_fd = pudn_http_listen(options->gateway_port, &s->gateway_port);

  return s->peer_fd >= 0 && s->gateway_fd >= 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

static void release_session(pudn_session *s) {
  sdk_finder_close(s); /* Its thread looks at the objects freed next */
  sdk_channels_close(s);
  sdk_drops_close(s);

  while (s->objects != NULL) {
    sdk_object *o = s->objects;

    s->objects = o->next;
    sdk_object_free(o);
  }

  if (s->peer_fd >= 0) {
    close(s->peer_fd);
  }

  if (s->gateway_fd >= 0) {
    close(s->gateway_fd);
  }

  if (s->lock_fd >= 0) {
    close(s->lock_fd);
  }

  sdk_activity_free(s->activity);
  free(s->state_dir);
  free(s->download_dir);
  sdk_changes_close(&s->changes);
  pthread_mutex_destroy(&s->pace_lock);
  sdk_queue_close(&s->queue);
  sdk_mirror_close(&s->mirror);
  pthread_mutex_destroy(&s->own_host.lock);
  sdk_gate_destroy(&s->gate);
  pthread_mutex_destroy(&s->save_lock);
  pthread_cond_destroy(&s->idle);
  pthread_mutex_destroy(&s->lock);
  free(s);
}

/*
 * NAME
 *      pudn_session_open - start a session and resume its objects
 *
 * SYNOPSIS
 *      int32_t pudn_session_open(const pudn_session_options *options,
 *                                pudn_session **out);
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK, PUDN_SDK_ERR_BUSY when another process holds the
 *      state folder, PUDN_SDK_ERR_NET when a port is taken, or another code.
 */
int32_t pudn_session_open(const pudn_session_options *options, pudn_session **out) {
  if (options == NULL || out == NULL || options->state_dir == NULL || options->download_dir == NULL ||
      options->state_dir[0] != '/' || options->download_dir[0] != '/') {
    return PUDN_SDK_ERR_ARG;
  }

  *out = NULL;

  pudn_session *s = (pudn_session *)calloc(1u, sizeof(*s));

  if (s == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_init(&s->lock, NULL);
  pthread_mutex_init(&s->save_lock, NULL);
  pthread_mutex_init(&s->pace_lock, NULL);
  sdk_mirror_open(&s->mirror);
  sdk_queue_open(&s->queue);
  pthread_mutex_init(&s->own_host.lock, NULL);
  sdk_gate_init(&s->gate);
  pthread_cond_init(&s->idle, NULL);
  s->lock_fd = -1;
  s->peer_fd = -1;
  s->gateway_fd = -1;
  s->no_discovery = options->no_discovery;
  s->local_only = options->local_only;
  s->state_dir = sdk_strdup(options->state_dir);
  s->download_dir = sdk_strdup(options->download_dir);
  pudn_session_set_limits(s, options->download_limit, options->upload_limit);
  s->activity = sdk_activity_open();

  int32_t made = sdk_changes_open(&s->changes);
  int32_t rc = made != PUDN_SDK_OK ? made : s->state_dir != NULL && s->download_dir != NULL && s->activity != NULL ? open_folders(s) : PUDN_SDK_ERR_OOM;

  rc = rc == PUDN_SDK_OK ? copy_endpoint(options->advertise, s->advertise) : rc;
  rc = rc == PUDN_SDK_OK ? copy_relays(s, options->relay) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_persist_secret(s, "token", s->token) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_persist_secret(s, "stream-token", s->stream_token) : rc;
  rc = rc == PUDN_SDK_OK ? open_ports(s, options) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_persist_load(s) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_drops_open(s) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_channels_open(s) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_finder_open(s, options->directory) : rc;

  if (rc != PUDN_SDK_OK) {
    release_session(s);

    return rc;
  }

  int ok = sdk_peer_attend(s) && sdk_session_spawn(s, sdk_peer_listen_main, s) && sdk_session_spawn(s, sdk_gateway_main, s) &&
           sdk_session_spawn(s, housekeeping_main, s);

  ok = ok && (s->no_discovery || s->local_only || sdk_session_spawn(s, sdk_peer_discover_main, s));

  if (!ok) {
    pudn_session_close(s);

    return PUDN_SDK_ERR_OOM;
  }

  uint32_t count = 0u;
  sdk_object **list = sdk_object_snapshot(s, &count);

  for (uint32_t i = 0u; i < count; ++i) {
    sdk_transfer_start(list[i]);
  }

  sdk_object_snapshot_free(list, count);
  *out = s;

  return PUDN_SDK_OK;
}

/* Stops every thread, saves, and frees; waits for transfers to let go */
void pudn_session_close(pudn_session *s) {
  if (s == NULL) {
    return;
  }

  atomic_store(&s->stopping, 1);
  pthread_mutex_lock(&s->lock);

  while (s->threads > 0u) {
    pthread_cond_wait(&s->idle, &s->lock);
  }

  pthread_mutex_unlock(&s->lock);
  (void)sdk_persist_save(s);
  release_session(s);
}

uint16_t pudn_session_peer_port(const pudn_session *s) {
  return s->peer_port;
}

uint16_t pudn_session_gateway_port(const pudn_session *s) {
  return s->gateway_port;
}

const char *pudn_session_token(const pudn_session *s) {
  return s->token;
}

int32_t pudn_session_stop_requested(const pudn_session *s) {
  return atomic_load(&s->stop_requested);
}

static uint64_t usable_limit(uint64_t limit) { return limit > 0u && limit < MIN_LIMIT_BYTES ? MIN_LIMIT_BYTES : limit; }

/* For one object, or for all of them together when it is NULL */
void sdk_session_limit(pudn_session *s, sdk_object *o, uint64_t download, uint64_t upload) {
  uint64_t *limit = o != NULL ? o->limit : s->limit;
  uint64_t *next = o != NULL ? o->pace_next : s->pace_next;

  pthread_mutex_lock(&s->pace_lock);
  limit[0] = usable_limit(download);
  limit[1] = usable_limit(upload);
  next[0] = 0u;
  next[1] = 0u;
  pthread_mutex_unlock(&s->pace_lock);
}

void pudn_session_set_limits(pudn_session *s, uint64_t download, uint64_t upload) { sdk_session_limit(s, NULL, download, upload); }

/* Whether two entries stand for the same content and names */
static int same_target(sdk_object *a, const sdk_object *b) {
  pthread_mutex_lock(&a->lock);

  int same = b->link.root_hex[0] != '\0'
    ? strcmp(a->link.root_hex, b->link.root_hex) == 0 &&
        (b->link.meta_hex[0] == '\0' || a->link.meta_hex[0] == '\0' || strcmp(a->link.meta_hex, b->link.meta_hex) == 0)
    : !a->owned && a->path != NULL && strcmp(a->path, b->path) == 0 && a->state != PUDN_STATE_ERROR && a->sign == b->sign && a->location == b->location &&
        (b->name[0] == '\0' || strcmp(a->name, b->name) == 0);

  pthread_mutex_unlock(&a->lock);

  return same;
}

void sdk_session_wake(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int idle = o->paused || o->state == PUDN_STATE_ERROR;

  o->paused = 0;
  o->hold = 0;

  if (idle) {
    o->state = PUDN_STATE_QUEUED;
    o->error[0] = '\0';

    for (uint32_t i = 0u; i < o->peer_count; ++i) {
      o->peers[i].retry_at = 0u;
    }
  }

  pthread_mutex_unlock(&o->lock);

  if (idle) {
    sdk_activity_note(o, ACTIVITY_STATE, (activity_facts) { 0 });
    sdk_transfer_start(o);
  }
}

static int has_failed(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int failed = o->state == PUDN_STATE_ERROR && !o->paused;

  pthread_mutex_unlock(&o->lock);

  return failed;
}

/*
 * Put a new object on the list, or fold it into the one already there. Takes
 * ownership of o.
 */
static int32_t enlist(pudn_session *s, sdk_object *o, char out_id[PUDN_SDK_ID_BYTES]) {
  pudn_parsed_uri link = o->link;
  int waits = o->paused;
  int told = o->told;

  pthread_mutex_lock(&s->lock);

  sdk_object **tail = &s->objects;

  while (*tail != NULL && !same_target(*tail, o)) {
    tail = &(*tail)->next;
  }

  sdk_object *kept = *tail;

  if (kept == NULL && s->object_count >= PUDN_SDK_MAX_OBJECTS) {
    pthread_mutex_unlock(&s->lock);
    sdk_object_free(o);

    return PUDN_SDK_ERR_LIMIT;
  }

  int fresh = kept == NULL;

  if (fresh) {
    *tail = o;
    kept = o;
    s->object_count++;
  }

  kept->refs++;
  pthread_mutex_unlock(&s->lock);

  if (fresh) {
    sdk_activity_begin(kept);
  } else {
    sdk_object_free(o);
  }

  sdk_finder_meet(s, &link, told);
  (told ? sdk_object_add_told : sdk_object_add_hints)(kept, &link);

  for (uint32_t i = 0u; fresh && i < s->own_relays; ++i) {
    sdk_object_add_peer(kept, s->relays[i], PEER_RELAY);
  }

  if (out_id != NULL) {
    memcpy(out_id, kept->id, PUDN_SDK_ID_BYTES);
  }

  if (fresh) {
    /* Before the transfer starts, so a crash cannot lose the request */
    (void)sdk_persist_add(kept);
    sdk_transfer_start(kept);
  } else if (!waits && has_failed(kept)) {
    sdk_session_wake(kept); /* Whoever asks again wants another try, not the old error */
  }

  sdk_object_release(kept);

  return PUDN_SDK_OK;
}

static sdk_object *new_object(pudn_session *s, const pudn_add_options *options, int owned) {
  static const pudn_add_options DEFAULTS = { NULL, 0u, 0, NULL, 0, PUDN_LOCATION_KEEP };

  options = options != NULL ? options : &DEFAULTS;

  if ((options->name != NULL && (!pudn_path_is_portable(options->name) || strchr(options->name, '/') != NULL)) ||
      options->block_size > PUDN_PLAYER_MAX_BLOCK_BYTES || (options->download_dir != NULL && options->download_dir[0] != '/') ||
      options->location < PUDN_LOCATION_KEEP || options->location > PUDN_LOCATION_TRY) {
    return NULL;
  }

  sdk_object *o = sdk_object_new(s);

  if (o == NULL) {
    return NULL;
  }

  o->owned = owned;
  o->hold = options->paused == PUDN_ADD_HELD && owned;
  o->paused = options->paused && !o->hold;
  o->state = o->paused ? PUDN_STATE_PAUSED : PUDN_STATE_QUEUED;
  o->sign = options->sign;
  o->added_at = (int64_t)time(NULL);
  sdk_queue_join(o);
  o->location = owned ? PUDN_LOCATION_KEEP : options->location;
  o->block_size = options->block_size;
  snprintf(o->name, sizeof(o->name), "%s", options->name != NULL ? options->name : "");
  o->download_dir = sdk_strdup(options->download_dir != NULL ? options->download_dir : s->download_dir);

  if (o->download_dir == NULL) {
    sdk_object_free(o);

    return NULL;
  }

  return o;
}

int32_t pudn_session_add_path(pudn_session *s, const char *path, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]) {
  char *real = path != NULL && path[0] == '/' ? realpath(path, NULL) : NULL;

  if (real == NULL) {
    return path != NULL && path[0] == '/' ? PUDN_SDK_ERR_IO : PUDN_SDK_ERR_ARG;
  }

  sdk_object *o = new_object(s, options, 0);

  if (o == NULL) {
    free(real);

    return PUDN_SDK_ERR_ARG;
  }

  o->path = real;

  return enlist(s, o, out_id);
}

int32_t pudn_session_add_link(pudn_session *s, const char *link, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]) {
  pudn_parsed_uri uri;

  if (link == NULL || pudn_uri_parse(link, &uri) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_object *o = new_object(s, options, 1);

  if (o == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  o->link = uri;
  snprintf(o->name, sizeof(o->name), "%s", uri.name);

  return enlist(s, o, out_id);
}

/* Whether an object that is here already is what the offer said */
static int is_as_agreed(pudn_session *s, const char *id, const char terms[65]) {
  char here[65];
  sdk_object *o = sdk_object_find(s, id);
  int same = o != NULL;

  if (o != NULL) {
    pthread_mutex_lock(&o->lock);

    if (o->desc != NULL) {
      sdk_terms(o->desc->name, o->desc->total_bytes, o->desc->file_count, here);
      same = strcmp(here, terms) == 0;
    }

    pthread_mutex_unlock(&o->lock);
    sdk_object_release(o);
  }

  return same;
}

int32_t sdk_session_take(pudn_session *s, const pudn_parsed_uri *link, const char *folder, const char terms[65], char out_id[PUDN_SDK_ID_BYTES]) {
  pudn_add_options options = { NULL, 0u, 0, folder, 0, PUDN_LOCATION_KEEP };
  sdk_object *o = new_object(s, &options, 1);

  if (o == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  o->link = *link;
  o->told = 1;
  memcpy(o->terms, terms, sizeof(o->terms));
  snprintf(o->name, sizeof(o->name), "%s", link->name);

  int32_t rc = enlist(s, o, out_id);

  return rc == PUDN_SDK_OK && !is_as_agreed(s, out_id, terms) ? PUDN_SDK_ERR_INTEGRITY : rc;
}

int32_t pudn_session_add_descriptor(pudn_session *s, const char *json, size_t len, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]) {
  pudn_descriptor *desc = NULL;

  if (json == NULL || len > PUDN_MAX_DESC_BYTES || pudn_descriptor_parse(json, len, &desc) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_object *o = new_object(s, options, 1);
  char *copy = o != NULL ? (char *)malloc(len + 1u) : NULL;

  if (copy == NULL) {
    pudn_descriptor_free(desc);
    sdk_object_free(o);

    return PUDN_SDK_ERR_OOM;
  }

  memcpy(copy, json, len);
  copy[len] = '\0';

  int32_t rc = sdk_object_set_descriptor(o, desc, copy, len);

  if (o->hold) {
    o->hold = 0; /* What it holds is known at once */
    o->paused = 1;
    o->state = PUDN_STATE_PAUSED;
  }

  rc = rc == PUDN_SDK_OK ? sdk_persist_descriptor(o) : rc;

  if (rc != PUDN_SDK_OK) {
    sdk_object_free(o);

    return rc;
  }

  char fresh[PUDN_SDK_ID_BYTES];
  char kept[PUDN_SDK_ID_BYTES];

  memcpy(fresh, o->id, sizeof(fresh));
  rc = enlist(s, o, kept);

  if (rc != PUDN_SDK_OK || strcmp(fresh, kept) != 0) {
    char leaf[64];

    snprintf(leaf, sizeof(leaf), "descriptors/%s.pudn", fresh);

    char *path = sdk_join(s->state_dir, leaf);

    if (path != NULL) {
      (void)unlink(path);
    }

    free(path);
  }

  if (rc == PUDN_SDK_OK && out_id != NULL) {
    memcpy(out_id, kept, sizeof(kept));
  }

  return rc;
}

int32_t pudn_session_pause(pudn_session *s, const char *id) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&o->lock);
  o->paused = 1;

  int waits = !o->runner_live;

  if (waits) {
    o->state = PUDN_STATE_PAUSED;
  }

  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);

  if (waits) {
    sdk_queue_leave(o);
  }

  sdk_activity_note(o, ACTIVITY_STATE, (activity_facts) { 0 });
  (void)sdk_persist_add(o);
  sdk_object_release(o);

  return PUDN_SDK_OK;
}

/* Also the way to retry an object that stopped with an error */
int32_t pudn_session_resume(pudn_session *s, const char *id) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_session_wake(o);
  (void)sdk_persist_add(o);
  sdk_object_release(o);

  return PUDN_SDK_OK;
}

/*
 * NAME
 *      pudn_session_remove - forget an object
 *
 * DESCRIPTION
 *      Unfinished downloads are always deleted. A finished download is deleted
 *      only when delete_data is set. Files the user shared are never touched.
 */
int32_t pudn_session_remove(pudn_session *s, const char *id, int32_t delete_data) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&s->lock);

  sdk_object **p = &s->objects;

  while (*p != NULL && *p != o) {
    p = &(*p)->next;
  }

  int listed = *p != NULL;

  if (listed) {
    *p = o->next;
    s->object_count--;
  }

  pthread_mutex_unlock(&s->lock);

  if (!listed) {
    sdk_object_release(o);

    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_changes_remove(&s->changes, o->id);
  pthread_mutex_lock(&o->lock);
  o->removed = 1;
  pthread_cond_broadcast(&o->changed);

  while (o->runner_live || o->workers > 0u) {
    pthread_cond_wait(&o->changed, &o->lock);
  }

  pthread_mutex_unlock(&o->lock);
  sdk_queue_leave(o);

  int32_t rc = PUDN_SDK_OK;

  if (o->owned && o->desc != NULL && o->part != NULL) {
    rc = sdk_storage_delete(o->desc, o->part);
  } else if (o->owned && o->desc != NULL && o->path != NULL && delete_data) {
    rc = sdk_storage_delete(o->desc, o->path);
  }

  sdk_activity_note(o, ACTIVITY_CLOSE, (activity_facts) { 0 });
  sdk_persist_forget(o);
  (void)sdk_persist_save(s);
  sdk_object_release(o); /* The reference taken by the lookup */
  sdk_object_release(o); /* The one the list held */

  return rc;
}

int32_t pudn_session_add_peer(pudn_session *s, const char *id, const char *endpoint) {
  pudn_endpoint ep;
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int32_t rc = endpoint != NULL && pudn_endpoint_parse(endpoint, &ep) == PUDN_PLAYER_OK ? PUDN_SDK_OK : PUDN_SDK_ERR_ARG;

  if (rc == PUDN_SDK_OK) {
    sdk_object_add_peer(o, endpoint, PEER_DIRECT);
    sdk_directory_contact(s->directory, endpoint, 0);
  }

  sdk_object_release(o);

  return rc;
}

static int32_t keep_source(sdk_object *o, const char *address) {
  int32_t rc = PUDN_SDK_OK;

  pthread_mutex_lock(&o->lock);

  uint32_t i = 0u;

  while (i < o->link.source_count && strcmp(o->link.sources[i], address) != 0) {
    ++i;
  }

  if (i == PUDN_URI_MAX_SOURCES) {
    rc = PUDN_SDK_ERR_LIMIT;
  } else if (i == o->link.source_count) {
    memcpy(o->link.sources[o->link.source_count++], address, strlen(address) + 1u);
  }

  pthread_mutex_unlock(&o->lock);

  return rc;
}

int32_t pudn_session_add_source(pudn_session *s, const char *id, const char *address) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int32_t rc = address != NULL && pudn_web_address_is_valid(address) ? keep_source(o, address) : PUDN_SDK_ERR_ARG;

  if (rc == PUDN_SDK_OK) {
    sdk_object_add_peer(o, address, PEER_WEB);
    rc = sdk_persist_save(s);
  }

  sdk_object_release(o);

  return rc;
}

/* Look up an object that already has its descriptor */
static sdk_object *find_ready(pudn_session *s, const char *id) {
  sdk_object *o = sdk_object_find(s, id);

  if (o != NULL) {
    pthread_mutex_lock(&o->lock);

    int ready = o->desc != NULL;

    pthread_mutex_unlock(&o->lock);

    if (!ready) {
      sdk_object_release(o);
      o = NULL;
    }
  }

  return o;
}

int32_t pudn_session_select(pudn_session *s, const char *id, const uint32_t *files, uint32_t count) {
  sdk_object *o = find_ready(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int32_t rc = PUDN_SDK_OK;

  for (uint32_t i = 0u; i < count; ++i) {
    rc = files[i] < o->desc->file_count ? rc : PUDN_SDK_ERR_ARG;
  }

  if (rc == PUDN_SDK_OK) {
    sdk_object_select(o, files, count);
    sdk_transfer_start(o);
  }

  sdk_object_release(o);

  return rc;
}

int32_t pudn_session_network(pudn_session *s, pudn_network_info *out) {
  pudn_endpoint outside;

  memset(out, 0, sizeof(*out));
  out->directory_on = s->directory != NULL;
  out->directory_nodes = sdk_directory_nodes(s->directory);
  outside.port = sdk_router_port(s->router);
  out->router_open = outside.port != 0u;

  if (outside.port != 0u && sdk_directory_seen_as(s->directory, outside.host)) {
    pudn_endpoint_format(&outside, out->address);
  }

  if (s->advertise[0] != '\0') {
    memcpy(out->address, s->advertise, sizeof(s->advertise));
  }

  return PUDN_SDK_OK;
}

int32_t pudn_session_status_json(pudn_session *s, char **out) {
  pudn_buf text = { NULL, 0u, 0u, 0 };
  pudn_network_info net;

  (void)pudn_session_network(s, &net);
  pthread_mutex_lock(&s->lock);

  uint32_t objects = s->object_count;

  pthread_mutex_unlock(&s->lock);
  pudn_buf_printf(&text, "{\"name\":\"pudn\",\"version\":\"%s\",\"engine\":%d,\"pid\":%ld,\"peerPort\":%u,\"gatewayPort\":%u,\"objects\":%u,",
                  PUDN_SDK_VERSION, PUDN_SDK_ABI_VERSION, (long)getpid(), (unsigned)s->peer_port, (unsigned)s->gateway_port, objects);
  pudn_buf_printf(&text, "\"network\":{\"directory\":%s,\"nodes\":%u,\"routerOpen\":%s,\"address\":", net.directory_on ? "true" : "false",
                  net.directory_nodes, net.router_open ? "true" : "false");
  pudn_buf_json(&text, net.address);
  pudn_buf_text(&text, "}}");
  *out = text.data;

  return text.failed ? PUDN_SDK_ERR_OOM : PUDN_SDK_OK;
}

int32_t pudn_session_list(pudn_session *s, pudn_object_info *out, uint32_t cap, uint32_t *count) {
  uint32_t total = 0u;
  sdk_object **list = sdk_object_snapshot(s, &total);

  if (list == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  for (uint32_t i = 0u; i < total && i < cap; ++i) {
    sdk_object_info(list[i], &out[i]);
  }

  sdk_object_snapshot_free(list, total);
  *count = total;

  return PUDN_SDK_OK;
}

int32_t pudn_session_info(pudn_session *s, const char *id, pudn_object_info *out) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_object_info(o, out);
  sdk_object_release(o);

  return PUDN_SDK_OK;
}

int32_t pudn_session_read(pudn_session *s, const char *id, uint64_t offset, size_t len, uint8_t *out) {
  sdk_object *o = find_ready(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_reader reader = { o, NULL, 0u, 0 };
  int32_t rc = sdk_reader_read(&reader, offset, len, out);

  sdk_reader_free(&reader);
  sdk_object_release(o);

  return rc;
}

int32_t pudn_session_share_link(pudn_session *s, const char *id, char **out) {
  pudn_buf link = { NULL, 0u, 0u, 0 };
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int32_t rc = sdk_object_link(o, &link);

  sdk_object_release(o);
  *out = link.data;

  return rc;
}

int32_t pudn_session_descriptor(pudn_session *s, const char *id, char **out) {
  sdk_object *o = find_ready(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  *out = sdk_strdup(o->json);
  sdk_object_release(o);

  return *out != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_OOM;
}

/* Address of one file for a player; an empty file picks the main media */
/* Where a player on this machine finds the content, up to the name of a file */
void sdk_object_stream(const sdk_object *o, pudn_buf *url) {
  const pudn_session *s = o->session;

  pudn_buf_printf(url, "http://%s:%u/stream/%s/%s/", PUDN_PLAYER_LOOPBACK_HOST, (unsigned)s->gateway_port, s->stream_token, o->id);
}

int32_t pudn_session_stream_url(pudn_session *s, const char *id, const char *file, char **out) {
  pudn_buf url = { NULL, 0u, 0u, 0 };
  sdk_object *o = find_ready(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  const char *path = file != NULL ? file : "";
  int known = path[0] == '\0';

  for (uint32_t i = 0u; i < o->desc->file_count; ++i) {
    known |= strcmp(o->desc->files[i].rel_path, path) == 0;
  }

  if (known) {
    sdk_object_stream(o, &url);
    pudn_percent_encode(&url, path, 1);
  }

  sdk_object_release(o);
  *out = url.data;

  return !known ? PUDN_SDK_ERR_ARG : url.failed ? PUDN_SDK_ERR_OOM : PUDN_SDK_OK;
}

char *sdk_object_place(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  const char *path = o->part != NULL ? o->part : o->path;
  char *copy = path != NULL ? sdk_strdup(path) : NULL;

  pthread_mutex_unlock(&o->lock);

  return copy;
}

/* Where the content is now, finished or not */
int32_t pudn_session_path(pudn_session *s, const char *id, char **out) {
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  *out = sdk_object_place(o);
  sdk_object_release(o);

  return *out != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_NOT_FOUND;
}
