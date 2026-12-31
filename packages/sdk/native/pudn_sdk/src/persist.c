/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Session state on disk. Block bitmaps are only a hint about where to resume:
 * every block is verified again before it is used.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"

#define SESSION_FILE "session.json"
#define ADDED_FILE "added.jsonl"     /* Objects as they are since the session file, one on each line */
#define SESSION_MAX_BYTES (512u * 1024u * 1024u)
#define PRIVATE_MODE 0600u

/* Read a small secret, creating it on first use */
int32_t sdk_persist_secret(pudn_session *s, const char *name, char out[PUDN_SDK_TOKEN_BYTES]) {
  char *path = sdk_join(s->state_dir, name);

  if (path == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  int32_t rc = PUDN_SDK_ERR_IO;
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

  if (fd >= 0) {
    ssize_t n = read(fd, out, PUDN_SDK_TOKEN_BYTES - 1u);

    close(fd);
    out[n > 0 ? n : 0] = '\0';
    rc = n == (ssize_t)(PUDN_SDK_TOKEN_BYTES - 1u) && pudn_is_digest_hex(out, 64u) ? PUDN_SDK_OK : PUDN_SDK_ERR_INTEGRITY;
  } else if (access(path, F_OK) != 0) {
    rc = sdk_random_hex(out, PUDN_SDK_TOKEN_BYTES - 1u);

    if (rc == PUDN_SDK_OK) {
      rc = pudn_write_file_atomic(path, out, PUDN_SDK_TOKEN_BYTES - 1u, PRIVATE_MODE);
    }
  }

  free(path);

  return rc;
}

static char *kept_path(const sdk_object *o, const char *ending) {
  char leaf[64];

  snprintf(leaf, sizeof(leaf), "descriptors/%s.%s", o->id, ending);

  return sdk_join(o->session->state_dir, leaf);
}

static char *descriptor_path(const sdk_object *o) { return kept_path(o, "pudn"); }

static char *edits_path(const sdk_object *o) { return kept_path(o, "edits"); }

/* Without them the files no longer match the descriptor, so a loss never gives away a place */
int32_t sdk_persist_edits(const sdk_object *o) {
  if (o->edits == NULL) {
    return PUDN_SDK_OK;
  }

  char *path = edits_path(o);
  int32_t rc = path != NULL ? sdk_edits_save(o->edits, path) : PUDN_SDK_ERR_OOM;

  free(path);

  return rc;
}

int32_t sdk_persist_descriptor(sdk_object *o) {
  char *path = descriptor_path(o);
  int32_t rc = path != NULL ? pudn_write_file_atomic(path, o->json, o->json_len, PRIVATE_MODE) : PUDN_SDK_ERR_OOM;

  free(path);

  return rc;
}

void sdk_persist_forget(sdk_object *o) {
  char *paths[] = { descriptor_path(o), edits_path(o) };

  for (size_t i = 0u; i < sizeof(paths) / sizeof(paths[0]); ++i) {
    if (paths[i] != NULL) {
      (void)unlink(paths[i]);
    }

    free(paths[i]);
  }
}

static void put_member(pudn_buf *buf, const char *key, const char *value) {
  if (value != NULL && value[0] != '\0') {
    pudn_buf_printf(buf, ",\"%s\":", key);
    pudn_buf_json(buf, value);
  }
}

/* One hexadecimal digit for every four blocks */
static void put_bits(pudn_buf *buf, const char *key, const uint8_t *flags, uint32_t count) {
  pudn_buf_printf(buf, ",\"%s\":\"", key);

  for (uint32_t i = 0u; i < count; i += 4u) {
    unsigned digit = 0u;

    for (uint32_t j = 0u; j < 4u && i + j < count; ++j) {
      digit |= flags[i + j] != 0u ? 1u << j : 0u;
    }

    pudn_buf_printf(buf, "%x", digit);
  }

  pudn_buf_text(buf, "\"");
}

static void get_bits(const char *text, uint8_t *flags, uint32_t count) {
  size_t len = strlen(text);

  for (uint32_t i = 0u; i < count; ++i) {
    char c = i / 4u < len ? text[i / 4u] : '0';
    unsigned digit = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a') + 10u : 0u;

    flags[i] = (uint8_t)((digit >> (i % 4u)) & 1u);
  }
}

/* Relays that are not ours, where whoever we sent this to still looks for it */
static void put_lent(pudn_buf *buf, sdk_object *o) {
  const pudn_session *s = o->session;
  const char *sep = ",\"lent\":[";
  uint32_t told = 0u;
  uint32_t count = 0u;

  for (uint32_t i = s->own_relays; i < s->relay_count; ++i) {
    if (sdk_object_meets_at(o, i)) {
      pudn_buf_printf(buf, "%s\"%s\"", sep, s->relays[i]);
      sep = ",";
      told |= atomic_load(&s->relay_told[i]) ? 1u << count : 0u;
      ++count;
    }
  }

  pudn_buf_text(buf, count > 0u ? "]" : "");

  if (told != 0u) {
    pudn_buf_printf(buf, ",\"lentTold\":%u", told); /* One bit for each in the list */
  }
}

/* One digit for each file, left out while nobody chose anything */
static void put_ranks(pudn_buf *buf, const sdk_object *o) {
  int chosen = 0;

  for (uint32_t i = 0u; i < o->desc->file_count; ++i) {
    chosen |= o->ranks[i] != WANT_USUAL;
  }

  pudn_buf_text(buf, chosen ? ",\"ranks\":\"" : "");

  for (uint32_t i = 0u; chosen && i < o->desc->file_count; ++i) {
    pudn_buf_printf(buf, "%u", (unsigned)o->ranks[i]);
  }

  pudn_buf_text(buf, chosen ? "\"" : "");
}

/* What a person decided about it. The object is locked. */
static void put_rules(pudn_buf *buf, sdk_object *o) {
  pudn_buf_printf(buf, ",\"turn\":%lld,\"addedAt\":%lld,\"finishedAt\":%lld,\"sharedMs\":%llu", (long long)o->turn.turn,
                  (long long)o->added_at, (long long)o->finished_at, (unsigned long long)o->shared_ms);
  put_member(buf, "label", o->label);
  put_member(buf, "movesTo", o->moves_to);
  pudn_buf_text(buf, o->hold ? ",\"hold\":true" : "");
  pudn_buf_text(buf, o->goal_met ? ",\"goalMet\":true" : "");

  if (o->has_goal) {
    pudn_buf_printf(buf, ",\"goalRatio\":%u,\"goalSeconds\":%llu", o->goal.ratio, (unsigned long long)o->goal.seconds);
  }
}

static void put_limits(pudn_buf *buf, sdk_object *o) {
  pthread_mutex_lock(&o->session->pace_lock);

  if (o->limit[0] != 0u || o->limit[1] != 0u) {
    pudn_buf_printf(buf, ",\"downloadLimit\":%llu,\"uploadLimit\":%llu", (unsigned long long)o->limit[0], (unsigned long long)o->limit[1]);
  }

  pthread_mutex_unlock(&o->session->pace_lock);
}

static int64_t signed_in(const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  const pudn_json_node *n = pudn_json_get(doc, node, key);

  return n != NULL && n->kind == PUDN_JSON_NUMBER ? (int64_t)strtoll(n->text, NULL, 10) : 0;
}

static uint64_t count_in(const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  uint64_t value = 0u;

  return pudn_json_u64(doc, node, key, &value) == PUDN_PLAYER_OK ? value : 0u;
}

static void restore_rules(sdk_object *o, const pudn_json_doc *doc, const pudn_json_node *node) {
  const char *label = pudn_json_str(doc, node, "label");
  const char *moves_to = pudn_json_str(doc, node, "movesTo");

  if (pudn_json_get(doc, node, "turn") != NULL) {
    sdk_queue_restore(o, signed_in(doc, node, "turn"));
  } else {
    sdk_queue_join(o);
  }

  o->added_at = signed_in(doc, node, "addedAt");
  o->finished_at = signed_in(doc, node, "finishedAt");
  o->shared_ms = count_in(doc, node, "sharedMs");
  o->hold = pudn_json_bool(doc, node, "hold", 0);
  o->goal_met = pudn_json_bool(doc, node, "goalMet", 0);
  o->has_goal = pudn_json_get(doc, node, "goalRatio") != NULL;
  o->goal.ratio = (uint32_t)count_in(doc, node, "goalRatio");
  o->goal.seconds = count_in(doc, node, "goalSeconds");
  o->limit[0] = count_in(doc, node, "downloadLimit");
  o->limit[1] = count_in(doc, node, "uploadLimit");
  sdk_text_clean(o->label, sizeof(o->label), label != NULL ? label : "", 0);
  free(o->moves_to);
  o->moves_to = moves_to != NULL && moves_to[0] == '/' ? sdk_strdup(moves_to) : NULL;
}

/* Whether all of it was here when its files got their names. One that has not begun has neither name nor unfinished files. */
static int is_whole(const sdk_object *o) { return o->part == NULL && o->path != NULL; }

static void put_object(pudn_buf *buf, sdk_object *o) {
  pudn_buf link = { NULL, 0u, 0u, 0 };

  pthread_mutex_lock(&o->lock);

  if (o->link.root_hex[0] != '\0') {
    (void)pudn_link_format(&o->link, &link);
  }

  pudn_buf_printf(buf, "{\"id\":\"%s\",\"owned\":%s,\"paused\":%s,\"sign\":%s,\"blockSize\":%u,\"uploaded\":%llu", o->id,
                  o->owned ? "true" : "false", o->paused ? "true" : "false", o->sign ? "true" : "false", o->block_size,
                  (unsigned long long)o->uploaded);

  if (o->location != PUDN_LOCATION_KEEP) {
    pudn_buf_printf(buf, ",\"location\":\"%s\",\"cleaned\":%u,\"unchecked\":%u", sdk_location_name(o->location), o->cleaned, o->unchecked);
  }

  put_member(buf, "link", link.data);
  put_member(buf, "name", o->name);
  put_member(buf, "path", o->path);
  put_member(buf, "part", o->part);
  put_member(buf, "downloadDir", o->download_dir);

  if (o->desc != NULL && !is_whole(o)) {
    put_bits(buf, "have", o->have, o->desc->block_count);
    put_bits(buf, "want", o->want, o->desc->block_count);
    put_ranks(buf, o);
  }

  put_rules(buf, o);

  if (o->told) {
    pudn_buf_printf(buf, ",\"terms\":\"%s\"", o->terms);
  }

  pthread_mutex_unlock(&o->lock);
  put_limits(buf, o);
  put_lent(buf, o);
  pudn_buf_text(buf, "}");
  pudn_buf_free(&link);
}

int32_t sdk_persist_save(pudn_session *s) {
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  uint32_t count = 0u;

  pthread_mutex_lock(&s->save_lock);
  atomic_store(&s->dirty, 0);

  sdk_object **list = sdk_object_snapshot(s, &count);

  pudn_buf_text(&buf, "{\"version\":1,\"objects\":[");

  for (uint32_t i = 0u; i < count; ++i) {
    pudn_buf_text(&buf, i > 0u ? "," : "");
    put_object(&buf, list[i]);
  }

  pudn_buf_text(&buf, "]}");

  char *path = sdk_join(s->state_dir, SESSION_FILE);
  char *added = sdk_join(s->state_dir, ADDED_FILE);
  int32_t rc = list == NULL || path == NULL || buf.failed ? PUDN_SDK_ERR_OOM : pudn_write_file_atomic(path, buf.data, buf.len, PRIVATE_MODE);

  if (rc != PUDN_SDK_OK) {
    atomic_store(&s->dirty, 1);
  } else if (added != NULL) {
    (void)unlink(added); /* All of it is in the list now */
  }

  free(added);
  free(path);
  pudn_buf_free(&buf);
  sdk_object_snapshot_free(list, count);
  pthread_mutex_unlock(&s->save_lock);

  return rc;
}

static int write_line(const char *path, const char *text, size_t len) {
  int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, (mode_t)PRIVATE_MODE);
  int ok = fd >= 0 && write(fd, text, len) == (ssize_t)len && fsync(fd) == 0;

  if (fd >= 0) {
    close(fd);
  }

  return ok;
}

/*
 * Remember one object that is new, or was paused or let go on, without writing
 * the others again. The line stands until the next whole save.
 */
int32_t sdk_persist_add(sdk_object *o) {
  pudn_session *s = o->session;
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  char *path = sdk_join(s->state_dir, ADDED_FILE);

  pthread_mutex_lock(&s->save_lock);
  pudn_buf_text(&buf, "\n"); /* Ends a line that was cut short */
  put_object(&buf, o);
  pudn_buf_text(&buf, "\n");

  int ok = path != NULL && !buf.failed && write_line(path, buf.data, buf.len);

  atomic_store(&s->dirty, 1);
  pthread_mutex_unlock(&s->save_lock);
  free(path);
  pudn_buf_free(&buf);

  return ok ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
}

static char *read_all(const char *path, size_t *len) {
  struct stat st;
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  char *text = NULL;

  if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size <= SESSION_MAX_BYTES) {
    text = (char *)malloc((size_t)st.st_size + 1u);

    if (text != NULL && pread(fd, text, (size_t)st.st_size, 0) == st.st_size) {
      text[st.st_size] = '\0';
      *len = (size_t)st.st_size;
    } else {
      free(text);
      text = NULL;
    }
  }

  if (fd >= 0) {
    close(fd);
  }

  return text;
}

static char *dup_member(const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  const char *text = pudn_json_str(doc, node, key);

  return text != NULL ? sdk_strdup(text) : NULL;
}

/* Restore the descriptor and, for an unfinished download, its progress */
static void restore_descriptor(sdk_object *o, const char *have, const char *want, const char *ranks) {
  char *path = descriptor_path(o);
  char *json = NULL;
  size_t len = 0u;
  pudn_descriptor *desc = NULL;
  char meta[65];
  int32_t rc = path != NULL ? pudn_descriptor_load(path, &json, &len, &desc) : PUDN_SDK_ERR_OOM;

  free(path);

  if (rc != PUDN_PLAYER_OK) {
    return;
  }

  if (pudn_secure_sha256_hex((const uint8_t *)json, len, meta) != PUDN_PLAYER_OK || strcmp(meta, o->link.meta_hex) != 0) {
    free(json);
    pudn_descriptor_free(desc);

    return;
  }

  uint32_t count = desc->block_count;
  uint8_t *flags = (uint8_t *)malloc(count);

  if (sdk_object_set_descriptor(o, desc, json, len) != PUDN_SDK_OK || flags == NULL) {
    free(flags);

    return;
  }

  if (o->location != PUDN_LOCATION_KEEP && (path = edits_path(o)) != NULL) {
    (void)sdk_edits_load(path, o->desc->total_bytes, &o->edits);
    free(path);
  }

  memset(flags, is_whole(o) ? 1 : 0, count);

  if (!is_whole(o) && have != NULL) {
    get_bits(have, flags, count);
  }

  for (uint32_t i = 0u; i < count; ++i) {
    if (flags[i]) {
      sdk_object_mark(o, i, 1);
    }
  }

  if (!is_whole(o) && want != NULL) {
    get_bits(want, flags, count);
    sdk_object_restore_wants(o, ranks, flags);
  }

  free(flags);
}

static sdk_object *restore_object(pudn_session *s, const pudn_json_doc *doc, const pudn_json_node *node) {
  const char *id = pudn_json_str(doc, node, "id");
  const char *link = pudn_json_str(doc, node, "link");
  const char *name = pudn_json_str(doc, node, "name");
  uint64_t block_size = 0u;
  sdk_object *o = id != NULL && strlen(id) == PUDN_SDK_ID_BYTES - 1u && strspn(id, "0123456789abcdef") == strlen(id) ? sdk_object_new(s) : NULL;

  if (o == NULL) {
    return NULL;
  }

  snprintf(o->id, sizeof(o->id), "%s", id);
  o->owned = pudn_json_bool(doc, node, "owned", 0);
  o->paused = pudn_json_bool(doc, node, "paused", 0);
  o->sign = pudn_json_bool(doc, node, "sign", 0);
  (void)pudn_json_u64(doc, node, "blockSize", &block_size);

  uint64_t cleaned = 0u;
  uint64_t unchecked = 0u;
  int32_t location = sdk_location_asked(doc, node);

  (void)pudn_json_u64(doc, node, "cleaned", &cleaned);
  (void)pudn_json_u64(doc, node, "unchecked", &unchecked);
  o->location = location >= 0 ? location : PUDN_LOCATION_REMOVE;
  o->cleaned = (uint32_t)cleaned;
  o->unchecked = (uint32_t)unchecked;
  (void)pudn_json_u64(doc, node, "uploaded", &o->uploaded);
  o->last_up = o->uploaded; /* Sent in an earlier session, so it is no speed now */
  o->block_size = block_size <= PUDN_PLAYER_MAX_BLOCK_BYTES ? (uint32_t)block_size : 0u;
  o->path = dup_member(doc, node, "path");
  o->part = dup_member(doc, node, "part");
  o->download_dir = dup_member(doc, node, "downloadDir");
  snprintf(o->name, sizeof(o->name), "%s", name != NULL ? name : "");

  if (link != NULL && pudn_uri_parse(link, &o->link) != PUDN_PLAYER_OK) {
    memset(&o->link, 0, sizeof(o->link));
  }

  if (o->download_dir == NULL) {
    o->download_dir = sdk_strdup(s->download_dir);
  }

  if (o->link.root_hex[0] != '\0') {
    restore_descriptor(o, pudn_json_str(doc, node, "have"), pudn_json_str(doc, node, "want"), pudn_json_str(doc, node, "ranks"));
  }

  if (o->download_dir == NULL || (o->owned && o->link.root_hex[0] == '\0') || (!o->owned && o->path == NULL)) {
    sdk_object_free(o);

    return NULL;
  }

  if (o->owned && o->desc == NULL) {
    /* Without its descriptor the object must be resolved from scratch */
    free(o->path);
    free(o->part);
    o->path = NULL;
    o->part = NULL;
  }

  restore_rules(o, doc, node);

  const char *terms = pudn_json_str(doc, node, "terms");

  if (terms != NULL) {
    o->told = 1;
    memcpy(o->terms, pudn_is_digest_hex(terms, strlen(terms)) ? terms : "", pudn_is_digest_hex(terms, strlen(terms)) ? sizeof(o->terms) : 1u);
  }

  const pudn_json_node *lent = pudn_json_get(doc, node, "lent");
  uint64_t lent_told = 0u;
  uint32_t at = 0u;

  (void)pudn_json_u64(doc, node, "lentTold", &lent_told);

  for (const pudn_json_node *n = lent != NULL && lent->kind == PUDN_JSON_ARRAY ? pudn_json_first(doc, lent) : NULL; n != NULL && at < SDK_MAX_RELAYS; n = pudn_json_next(doc, n), ++at) {
    if (n->kind == PUDN_JSON_STRING) {
      sdk_object_lend(o, n->text, (int)(lent_told >> at & 1u));
    }
  }

  o->state = o->paused ? PUDN_STATE_PAUSED : PUDN_STATE_QUEUED;
  (o->told ? sdk_object_add_told : sdk_object_add_hints)(o, &o->link);

  for (uint32_t i = 0u; i < s->own_relays; ++i) {
    sdk_object_add_peer(o, s->relays[i], PEER_RELAY);
  }

  return o;
}

static sdk_object *listed(const pudn_session *s, const char *id) {
  sdk_object *o = s->objects;

  while (o != NULL && strcmp(o->id, id) != 0) {
    o = o->next;
  }

  return o;
}

static sdk_object **list_restored(pudn_session *s, sdk_object **tail, const pudn_json_doc *doc, const pudn_json_node *node) {
  sdk_object *o = node->kind == PUDN_JSON_OBJECT && s->object_count < PUDN_SDK_MAX_OBJECTS ? restore_object(s, doc, node) : NULL;

  if (o == NULL) {
    return tail;
  }

  *tail = o;
  s->object_count++;
  sdk_activity_begin(o);

  return &o->next;
}

static int32_t load_session(pudn_session *s, const char *path) {
  size_t len = 0u;

  errno = 0;

  char *text = read_all(path, &len);

  if (text == NULL && errno == ENOENT) {
    return PUDN_SDK_OK;
  }

  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, len) : NULL;
  const pudn_json_node *objects = doc != NULL ? pudn_json_get(doc, pudn_json_root(doc), "objects") : NULL;
  int32_t rc = PUDN_SDK_OK;

  if (objects == NULL || objects->kind != PUDN_JSON_ARRAY) {
    /* Keep the unreadable file for the user instead of overwriting it */
    char *aside = sdk_join(s->state_dir, SESSION_FILE ".damaged");

    rc = aside != NULL && rename(path, aside) == 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
    free(aside);
  } else {
    sdk_object **tail = &s->objects;

    for (const pudn_json_node *n = pudn_json_first(doc, objects); n != NULL; n = pudn_json_next(doc, n)) {
      tail = list_restored(s, tail, doc, n);
    }
  }

  pudn_json_free(doc);
  free(text);

  return rc;
}

/* Of an object that is there already a line tells what a person decided since, and no progress. One that was cut short is left out */
static void load_added(pudn_session *s, const char *path) {
  size_t len = 0u;
  char *text = read_all(path, &len);
  sdk_object **tail = &s->objects;

  while (*tail != NULL) {
    tail = &(*tail)->next;
  }

  char *rest = text;

  for (char *line = text != NULL ? strsep(&rest, "\n") : NULL; line != NULL; line = strsep(&rest, "\n")) {
    pudn_json_doc *doc = line[0] != '\0' ? pudn_json_parse(line, strlen(line)) : NULL;
    const pudn_json_node *node = doc != NULL ? pudn_json_root(doc) : NULL;
    const char *id = node != NULL && node->kind == PUDN_JSON_OBJECT ? pudn_json_str(doc, node, "id") : NULL;
    sdk_object *known = id != NULL ? listed(s, id) : NULL;

    if (known != NULL) {
      known->paused = pudn_json_bool(doc, node, "paused", 0);
      known->state = known->paused ? PUDN_STATE_PAUSED : PUDN_STATE_QUEUED;
      restore_rules(known, doc, node);
    } else if (id != NULL) {
      tail = list_restored(s, tail, doc, node);
    }

    atomic_store(&s->dirty, 1);
    pudn_json_free(doc);
  }

  free(text);
}

/* Runs before any session thread starts, so the list needs no lock */
int32_t sdk_persist_load(pudn_session *s) {
  char *path = sdk_join(s->state_dir, SESSION_FILE);
  char *added = sdk_join(s->state_dir, ADDED_FILE);
  int32_t rc = path != NULL && added != NULL ? load_session(s, path) : PUDN_SDK_ERR_OOM;

  if (rc == PUDN_SDK_OK) {
    load_added(s, added);
  }

  free(path);
  free(added);

  return rc;
}
