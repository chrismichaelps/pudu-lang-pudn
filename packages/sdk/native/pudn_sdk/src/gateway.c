/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Local HTTP gateway. Control lives under /v1 and needs the bearer token. Media
 * players cannot send headers, so stream addresses carry a second token that
 * can only read.
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "engine.h"

#define EVENT_STEP_MS 250
#define EVENT_KEEPALIVE_MS 15000u
#define JSON_TYPE "application/json"

typedef struct {
  pudn_session *session;
  int fd;
} http_job;

typedef struct {
  pudn_session *session;
  pudn_http_request *req;
  sdk_object *object;               /* Set for routes under one object */
} http_call;

static int32_t reply_text(const http_call *c, int32_t status, const char *type, const char *text) {
  return pudn_http_respond(c->req, status, type, text, strlen(text));
}

typedef struct {
  int32_t code;
  int32_t status;
} code_status;

static const code_status CODE_STATUS[] = {
  { PUDN_SDK_OK, 200 }, { PUDN_SDK_ERR_ARG, 400 }, { PUDN_SDK_ERR_IO, 400 }, { PUDN_SDK_ERR_INTEGRITY, 400 },
  { PUDN_SDK_ERR_NOT_FOUND, 404 }, { PUDN_SDK_ERR_LIMIT, 409 }, { PUDN_SDK_ERR_BUSY, 409 }, { PUDN_SDK_ERR_CANCELLED, 409 }, { PUDN_SDK_ERR_NET, 502 }
};

static int32_t reply_code(const http_call *c, int32_t code) {
  int32_t status = 500;
  pudn_buf body = { NULL, 0u, 0u, 0 };

  for (size_t i = 0u; i < sizeof(CODE_STATUS) / sizeof(CODE_STATUS[0]); ++i) {
    if (CODE_STATUS[i].code == code) {
      status = CODE_STATUS[i].status;
    }
  }

  if (code == PUDN_SDK_OK) {
    return reply_text(c, 200, JSON_TYPE, "{\"ok\":true}");
  }

  pudn_buf_text(&body, "{\"error\":");
  pudn_buf_json(&body, pudn_sdk_error_text(code));
  pudn_buf_printf(&body, ",\"code\":%d}", code);

  int32_t rc = body.failed ? PUDN_SDK_ERR_OOM : reply_text(c, status, JSON_TYPE, body.data);

  pudn_buf_free(&body);

  return rc;
}

static int32_t reply_owned(const http_call *c, int32_t code, int32_t status, const char *type, char *text) {
  int32_t rc = code == PUDN_SDK_OK ? reply_text(c, status, type, text) : reply_code(c, code);

  pudn_sdk_free(text);

  return rc;
}

static void put_text(pudn_buf *buf, const char *key, const char *value) {
  pudn_buf_printf(buf, ",\"%s\":", key);
  pudn_buf_json(buf, value);
}

void sdk_object_put(pudn_buf *buf, sdk_object *o) {
  pudn_object_info i;
  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_buf url = { NULL, 0u, 0u, 0 };

  sdk_object_info(o, &i);
  (void)sdk_object_link(o, &link);

  char *path = sdk_object_place(o);

  if (sdk_object_is_ready(o)) {
    sdk_object_stream(o, &url);
  }

  pudn_buf_printf(buf, "{\"id\":\"%s\",\"number\":%u,\"state\":\"%s\"", i.id, o->work, pudn_state_name(i.state));
  put_text(buf, "name", i.name);
  put_text(buf, "objectId", i.object_id);
  put_text(buf, "link", link.data != NULL ? link.data : "");
  put_text(buf, "path", path != NULL ? path : "");
  put_text(buf, "streamUrl", url.data != NULL ? url.data : "");
  put_text(buf, "error", i.error);
  put_text(buf, "publisherKey", i.publisher_key);
  put_text(buf, "label", i.label);
  pudn_buf_printf(buf, ",\"signed\":%s,\"downloaded\":%s,\"totalBytes\":%llu,\"doneBytes\":%llu,\"blockCount\":%u,\"doneBlocks\":%u,"
                       "\"fileCount\":%u,\"peersKnown\":%u,\"peersActive\":%u,\"downloadRate\":%llu,\"uploadRate\":%llu,\"uploadedBytes\":%llu,"
                       "\"location\":\"%s\",\"cleanedFiles\":%u,\"uncheckedFiles\":%u",
                  i.is_signed ? "true" : "false", o->owned ? "true" : "false", (unsigned long long)i.total_bytes,
                  (unsigned long long)i.done_bytes, i.block_count, i.done_blocks, i.file_count, i.peers_known, i.peers_active,
                  (unsigned long long)i.down_rate, (unsigned long long)i.up_rate, (unsigned long long)i.uploaded_bytes,
                  sdk_location_name(i.location), i.cleaned_files, i.unchecked_files);
  pudn_buf_printf(buf, ",\"turn\":%lld,\"addedAt\":%lld,\"finishedAt\":%lld,\"checkedBytes\":%llu,\"downloadLimit\":%llu,\"uploadLimit\":%llu,"
                       "\"ownGoal\":%s,\"goalRatio\":%u,\"goalSeconds\":%llu,\"goalMet\":%s}",
                  (long long)i.turn, (long long)i.added_at, (long long)i.finished_at, (unsigned long long)i.checked_bytes,
                  (unsigned long long)i.download_limit, (unsigned long long)i.upload_limit, i.has_goal ? "true" : "false",
                  i.goal_ratio, (unsigned long long)i.goal_seconds, i.goal_met ? "true" : "false");
  pudn_buf_free(&link);
  pudn_buf_free(&url);
  free(path);
}

static int32_t take_buf(pudn_buf *buf, char **out) {
  if (buf->failed) {
    pudn_buf_free(buf);

    return PUDN_SDK_ERR_OOM;
  }

  *out = buf->data;

  return PUDN_SDK_OK;
}

int32_t pudn_session_objects_json(pudn_session *s, char **out) {
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  uint32_t count = 0u;
  sdk_object **list = sdk_object_snapshot(s, &count);

  pudn_buf_text(&buf, "{\"objects\":[");

  for (uint32_t i = 0u; i < count; ++i) {
    pudn_buf_text(&buf, i > 0u ? "," : "");
    sdk_object_put(&buf, list[i]);
  }

  pudn_buf_text(&buf, "]}");
  sdk_object_snapshot_free(list, count);

  return take_buf(&buf, out);
}

int32_t pudn_session_object_json(pudn_session *s, const char *id, char **out) {
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_object_put(&buf, o);
  sdk_object_release(o);

  return take_buf(&buf, out);
}

/* How much of one file is here, and whether it was asked for */
static void measure_file(sdk_object *o, uint32_t file, uint64_t *done, int *selected) {
  const pudn_descriptor *d = o->desc;
  const pudn_bundle_file *f = &d->files[file];

  *done = 0u;
  *selected = 1;

  if (f->length == 0u) {
    return;
  }

  uint64_t end = f->offset + f->length;

  pthread_mutex_lock(&o->lock);

  for (uint32_t b = pudn_descriptor_block_at(d, f->offset); b < d->block_count && d->offsets[b] < end; ++b) {
    uint64_t from = d->offsets[b] > f->offset ? d->offsets[b] : f->offset;
    uint64_t to = d->offsets[b + 1u] < end ? d->offsets[b + 1u] : end;

    *done += o->have[b] ? to - from : 0u;
    *selected &= o->want[b] != WANT_NOT;
  }

  pthread_mutex_unlock(&o->lock);
}

int32_t pudn_session_files_json(pudn_session *s, const char *id, char **out) {
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  sdk_object *o = sdk_object_find(s, id);
  char *url = NULL;

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  if (pudn_session_stream_url(s, id, NULL, &url) != PUDN_SDK_OK) {
    sdk_object_release(o); /* No descriptor yet */

    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pudn_buf_text(&buf, "{\"files\":[");

  for (uint32_t i = 0u; i < o->desc->file_count; ++i) {
    const pudn_bundle_file *f = &o->desc->files[i];
    uint64_t done = 0u;
    int selected = 1;

    measure_file(o, i, &done, &selected);
    pudn_buf_printf(&buf, "%s{\"index\":%u", i > 0u ? "," : "", i);
    put_text(&buf, "path", f->rel_path);
    put_text(&buf, "mimeType", f->mime_type);
    put_text(&buf, "kind", pudn_media_kind_name(f->kind));
    put_text(&buf, "priority", sdk_want_name(o->ranks[i]));
    pudn_buf_printf(&buf, ",\"offset\":%llu,\"length\":%llu,\"doneBytes\":%llu,\"selected\":%s,\"playable\":%s,\"streamUrl\":\"%s",
                    (unsigned long long)f->offset, (unsigned long long)f->length, (unsigned long long)done,
                    selected ? "true" : "false", f->browser_playable ? "true" : "false", url);
    pudn_percent_encode(&buf, f->rel_path, 1);
    pudn_buf_text(&buf, "\"}");
  }

  pudn_buf_text(&buf, "]}");
  free(url);
  sdk_object_release(o);

  return take_buf(&buf, out);
}

static int32_t get_status(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_status_json(c->session, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t get_objects(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_objects_json(c->session, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

typedef int32_t (*add_fn)(pudn_session *s, const char *value, size_t len, const pudn_add_options *options, char *id);

static int32_t add_path(pudn_session *s, const char *value, size_t len, const pudn_add_options *options, char *id) {
  (void)len;

  return pudn_session_add_path(s, value, options, id);
}

static int32_t add_link(pudn_session *s, const char *value, size_t len, const pudn_add_options *options, char *id) {
  (void)len;

  return pudn_session_add_link(s, value, options, id);
}

typedef struct {
  const char *member;
  add_fn add;
} source_kind;

static const source_kind SOURCE_KINDS[] = {
  { "path", add_path }, { "link", add_link }, { "descriptor", pudn_session_add_descriptor }
};

static int32_t post_objects(http_call *c) {
  pudn_json_doc *doc = pudn_json_parse(c->req->body, c->req->body_len);
  const pudn_json_node *root = doc != NULL ? pudn_json_root(doc) : NULL;
  char id[PUDN_SDK_ID_BYTES];
  int32_t rc = PUDN_SDK_ERR_ARG;

  if (root != NULL && root->kind == PUDN_JSON_OBJECT) {
    uint64_t block_size = 0u;

    (void)pudn_json_u64(doc, root, "blockSize", &block_size);

    pudn_add_options options = {
      pudn_json_str(doc, root, "name"), block_size <= PUDN_PLAYER_MAX_BLOCK_BYTES ? (uint32_t)block_size : UINT32_MAX,
      pudn_json_bool(doc, root, "sign", 0), pudn_json_str(doc, root, "downloadDir"),
      pudn_json_bool(doc, root, "hold", 0) ? PUDN_ADD_HELD : pudn_json_bool(doc, root, "paused", 0) ? PUDN_ADD_PAUSED : PUDN_ADD_STARTED,
      sdk_location_asked(doc, root)
    };

    for (size_t i = 0u; i < sizeof(SOURCE_KINDS) / sizeof(SOURCE_KINDS[0]); ++i) {
      const pudn_json_node *value = pudn_json_get(doc, root, SOURCE_KINDS[i].member);

      if (value != NULL && value->kind == PUDN_JSON_STRING) {
        rc = SOURCE_KINDS[i].add(c->session, value->text, value->len, &options, id);
        break;
      }
    }
  }

  pudn_json_free(doc);

  char *text = NULL;

  rc = rc == PUDN_SDK_OK ? pudn_session_object_json(c->session, id, &text) : rc;

  return reply_owned(c, rc, 201, JSON_TYPE, text);
}

static int32_t post_limits(http_call *c) {
  pudn_json_doc *doc = pudn_json_parse(c->req->body, c->req->body_len);
  uint64_t down = 0u;
  uint64_t up = 0u;
  int ok = doc != NULL && pudn_json_u64(doc, pudn_json_root(doc), "download", &down) == PUDN_PLAYER_OK &&
           pudn_json_u64(doc, pudn_json_root(doc), "upload", &up) == PUDN_PLAYER_OK;

  pudn_json_free(doc);

  if (ok) {
    pudn_session_set_limits(c->session, down, up);
  }

  return reply_code(c, ok ? PUDN_SDK_OK : PUDN_SDK_ERR_ARG);
}

static int32_t post_shutdown(http_call *c) {
  int32_t rc = reply_code(c, PUDN_SDK_OK);

  atomic_store(&c->session->stop_requested, 1);

  return rc;
}

static int32_t get_object(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_object_json(c->session, c->object->id, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t delete_object(http_call *c) {
  char data[8];
  int wipe = pudn_http_query(c->req, "data", data, sizeof(data)) == PUDN_PLAYER_OK && strcmp(data, "1") == 0;

  return reply_code(c, pudn_session_remove(c->session, c->object->id, wipe));
}

static int32_t get_files(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_files_json(c->session, c->object->id, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t get_descriptor(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_descriptor(c->session, c->object->id, &text);

  return reply_owned(c, rc, 200, "application/vnd.pudn+json", text);
}

static int32_t post_pause(http_call *c) {
  return reply_code(c, pudn_session_pause(c->session, c->object->id));
}

static int32_t post_resume(http_call *c) {
  return reply_code(c, pudn_session_resume(c->session, c->object->id));
}

/* Hand one address from the body to the session */
static int32_t post_address(http_call *c, const char *member, int32_t (*add)(pudn_session *s, const char *id, const char *address)) {
  pudn_json_doc *doc = pudn_json_parse(c->req->body, c->req->body_len);
  const char *address = doc != NULL ? pudn_json_str(doc, pudn_json_root(doc), member) : NULL;
  int32_t rc = address != NULL ? add(c->session, c->object->id, address) : PUDN_SDK_ERR_ARG;

  pudn_json_free(doc);

  return reply_code(c, rc);
}

static int32_t post_peers(http_call *c) { return post_address(c, "peer", pudn_session_add_peer); }

static int32_t post_sources(http_call *c) { return post_address(c, "web", pudn_session_add_source); }

/* {"files":[0,2]} downloads only those; an empty list means everything */
static int32_t post_select(http_call *c) {
  uint32_t files[PUDN_PLAYER_MAX_BUNDLE_FILES];
  uint32_t count = 0u;
  pudn_json_doc *doc = pudn_json_parse(c->req->body, c->req->body_len);
  const pudn_json_node *list = doc != NULL ? pudn_json_get(doc, pudn_json_root(doc), "files") : NULL;
  int ok = list != NULL && list->kind == PUDN_JSON_ARRAY && list->count <= PUDN_PLAYER_MAX_BUNDLE_FILES;

  for (const pudn_json_node *n = ok ? pudn_json_first(doc, list) : NULL; n != NULL; n = pudn_json_next(doc, n)) {
    ok = ok && n->kind == PUDN_JSON_NUMBER && n->len < 5u && strspn(n->text, "0123456789") >= n->len;
    files[count++] = ok ? (uint32_t)strtoul(n->text, NULL, 10) : 0u;
  }

  pudn_json_free(doc);

  return reply_code(c, ok ? pudn_session_select(c->session, c->object->id, files, count) : PUDN_SDK_ERR_ARG);
}

static int32_t get_details(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_details_json(c->session, c->object->id, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t get_drops(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_drops_json(c->session, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t get_channels(http_call *c) {
  char *text = NULL;
  int32_t rc = pudn_session_channels_json(c->session, &text);

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t post_channel(http_call *c, const char *action) {
  char *text = NULL;
  int32_t rc = c->req->body != NULL ? pudn_session_channel(c->session, action, c->req->body, &text) : PUDN_SDK_ERR_ARG;

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t post_manage(http_call *c, const char *action) {
  char *text = NULL;
  int32_t rc = c->req->body != NULL ? pudn_session_manage(c->session, action, c->req->body, &text) : PUDN_SDK_ERR_ARG;

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

static int32_t post_drop(http_call *c, const char *action) {
  char *text = NULL;
  int32_t rc = c->req->body != NULL ? pudn_session_drop(c->session, action, c->req->body, &text) : PUDN_SDK_ERR_ARG;

  return reply_owned(c, rc, 200, JSON_TYPE, text);
}

typedef struct {
  const char *name;
  int32_t (*tell)(pudn_session *s, char **out);
} feed;

static const feed FEEDS[] = { { "objects", pudn_session_objects_json }, { "drops", pudn_session_drops_json },
                              { "channels", pudn_session_channels_json } };
#define FEED_COUNT (sizeof(FEEDS) / sizeof(FEEDS[0]))

static int32_t send_event(const http_call *c, const char *name, const char *text) {
  char head[64];
  int len = snprintf(head, sizeof(head), "event: %s\ndata: ", name);
  int32_t rc = pudn_net_send_all(c->req->fd, head, (size_t)len);

  rc = rc == PUDN_PLAYER_OK ? pudn_net_send_all(c->req->fd, text, strlen(text)) : rc;

  return rc == PUDN_PLAYER_OK ? pudn_net_send_all(c->req->fd, "\n\n", 2u) : rc;
}

/* A whole list again whenever anything in it changed */
static int32_t get_events(http_call *c) {
  char *last[FEED_COUNT] = { NULL };
  uint64_t sent = 0u;
  int32_t rc = pudn_http_begin_stream(c->req, "text/event-stream");

  while (rc == PUDN_PLAYER_OK && !atomic_load(&c->session->stopping)) {
    uint64_t now = sdk_now_ms();

    for (size_t i = 0u; rc == PUDN_PLAYER_OK && i < FEED_COUNT; ++i) {
      char *text = NULL;

      if (FEEDS[i].tell(c->session, &text) == PUDN_SDK_OK && (last[i] == NULL || strcmp(last[i], text) != 0)) {
        rc = send_event(c, FEEDS[i].name, text);
        sent = now;
        free(last[i]);
        last[i] = text;
      } else {
        free(text);
      }
    }

    if (rc == PUDN_PLAYER_OK && now - sent > EVENT_KEEPALIVE_MS) {
      rc = pudn_net_send_all(c->req->fd, ":\n\n", 3u);
      sent = now;
    }

    struct pollfd pfd = { c->req->fd, POLLIN, 0 };

    if (poll(&pfd, 1u, EVENT_STEP_MS) > 0) {
      break; /* The reader never writes, so this is it hanging up */
    }
  }

  for (size_t i = 0u; i < FEED_COUNT; ++i) {
    free(last[i]);
  }

  return rc;
}

typedef struct {
  const char *method;
  const char *path;                 /* Below /v1, or below one object */
  int32_t (*run)(http_call *c);
} route;

static const route SESSION_ROUTES[] = {
  { "GET", "/status", get_status }, { "GET", "/objects", get_objects }, { "POST", "/objects", post_objects },
  { "GET", "/events", get_events }, { "POST", "/limits", post_limits }, { "POST", "/shutdown", post_shutdown },
  { "GET", "/drops", get_drops }, { "GET", "/channels", get_channels }
};

static const route OBJECT_ROUTES[] = {
  { "GET", "", get_object }, { "DELETE", "", delete_object }, { "GET", "/files", get_files },
  { "GET", "/details", get_details },
  { "GET", "/descriptor", get_descriptor }, { "POST", "/pause", post_pause }, { "POST", "/resume", post_resume },
  { "POST", "/peers", post_peers }, { "POST", "/sources", post_sources }, { "POST", "/select", post_select }
};

static int32_t dispatch(http_call *c, const route *routes, size_t count, const char *path) {
  int known = 0;

  for (size_t i = 0u; i < count; ++i) {
    if (strcmp(routes[i].path, path) == 0) {
      known = 1;

      if (strcmp(routes[i].method, c->req->method) == 0) {
        return routes[i].run(c);
      }
    }
  }

  return pudn_http_respond_error(c->req, known ? 405 : 404);
}

/* Compare without revealing how much of the secret matched */
static int same_secret(const char *given, const char *secret) {
  size_t len = strlen(secret);
  unsigned diff = 0u;

  if (strlen(given) != len) {
    return 0;
  }

  for (size_t i = 0u; i < len; ++i) {
    diff |= (unsigned)(given[i] ^ secret[i]);
  }

  return diff == 0u;
}

static int is_authorized(const http_call *c) {
  char value[128];

  return pudn_http_header(c->req, "Authorization", value, sizeof(value)) == 1 && strncmp(value, "Bearer ", 7u) == 0 &&
         same_secret(value + 7, c->session->token);
}

/* Split "<id><rest>" and hold the object while its route runs */
static int32_t with_object(http_call *c, const char *path, int32_t (*run)(http_call *c, const char *rest)) {
  char id[PUDN_SDK_ID_BYTES];
  size_t len = strcspn(path, "/");

  if (len != sizeof(id) - 1u) {
    return pudn_http_respond_error(c->req, 404);
  }

  memcpy(id, path, len);
  id[len] = '\0';
  c->object = sdk_object_find(c->session, id);

  if (c->object == NULL) {
    return pudn_http_respond_error(c->req, 404);
  }

  int32_t rc = run(c, path + len);

  sdk_object_release(c->object);

  return rc;
}

static int32_t run_object_route(http_call *c, const char *rest) {
  return dispatch(c, OBJECT_ROUTES, sizeof(OBJECT_ROUTES) / sizeof(OBJECT_ROUTES[0]), rest);
}

static int32_t serve_control(http_call *c, const char *path) {
  static const char OBJECTS[] = "/objects/";

  /* The name of the action is what follows */
  static const struct {
    const char *path;
    int32_t (*post)(http_call *c, const char *action);
  } LISTS[] = { { "/drops/", post_drop }, { "/channels/", post_channel }, { "/manage/", post_manage } };

  if (!is_authorized(c)) {
    return pudn_http_respond_error(c->req, 401);
  }

  if (strncmp(path, OBJECTS, sizeof(OBJECTS) - 1u) == 0) {
    return with_object(c, path + sizeof(OBJECTS) - 1u, run_object_route);
  }

  for (size_t i = 0u; i < sizeof(LISTS) / sizeof(LISTS[0]); ++i) {
    size_t len = strlen(LISTS[i].path);

    if (strncmp(path, LISTS[i].path, len) == 0) {
      return strcmp(c->req->method, "POST") == 0 ? LISTS[i].post(c, path + len) : pudn_http_respond_error(c->req, 405);
    }
  }

  return dispatch(c, SESSION_ROUTES, sizeof(SESSION_ROUTES) / sizeof(SESSION_ROUTES[0]), path);
}

static int32_t send_content(http_call *c, const char *rest) {
  sdk_object *o = c->object;
  char download[8];

  pthread_mutex_lock(&o->lock);

  int ready = o->desc != NULL;

  pthread_mutex_unlock(&o->lock);

  const char *path = rest[0] == '/' ? rest + 1 : rest;
  const pudn_bundle_file *file = NULL;

  for (uint32_t i = 0u; ready && i < o->desc->file_count; ++i) {
    const pudn_bundle_file *f = &o->desc->files[i];

    if (path[0] != '\0' ? strcmp(f->rel_path, path) == 0 : f->kind == PUDN_MEDIA_VIDEO || f->kind == PUDN_MEDIA_AUDIO) {
      file = f;
      break;
    }
  }

  if (file == NULL && ready && path[0] == '\0') {
    file = &o->desc->files[0];
  }

  if (file == NULL) {
    return pudn_http_respond_error(c->req, 404);
  }

  sdk_reader reader = { o, NULL, 0u, 0 };
  int attachment = pudn_http_query(c->req, "download", download, sizeof(download)) == PUDN_PLAYER_OK;
  int32_t rc = pudn_http_send_range(c->req, sdk_reader_read, &reader, file, attachment);

  sdk_reader_free(&reader);

  return rc;
}

static int32_t serve_stream(http_call *c, const char *path) {
  char token[PUDN_SDK_TOKEN_BYTES];
  size_t len = strcspn(path, "/");

  if (len != sizeof(token) - 1u || path[len] != '/') {
    return pudn_http_respond_error(c->req, 401);
  }

  memcpy(token, path, len);
  token[len] = '\0';

  if (!same_secret(token, c->session->stream_token)) {
    return pudn_http_respond_error(c->req, 401);
  }

  if (strcmp(c->req->method, "GET") != 0 && strcmp(c->req->method, "HEAD") != 0) {
    return pudn_http_respond_error(c->req, 405);
  }

  return with_object(c, path + len + 1u, send_content);
}

typedef struct {
  const char *prefix;
  int32_t (*serve)(http_call *c, const char *path);
} area;

static const area AREAS[] = { { "/v1", serve_control }, { "/stream/", serve_stream } };

static void serve_request(pudn_session *s, int fd) {
  pudn_http_request req;
  int32_t status = pudn_http_read_request(fd, PUDN_MAX_DESC_BYTES * 2u, &req);
  http_call call = { s, &req, NULL };

  if (status > 0) {
    (void)pudn_http_respond_error(&req, status);
  } else if (status == 0 && strcmp(req.method, "OPTIONS") == 0) {
    (void)pudn_http_respond(&req, 204, NULL, NULL, 0u);
  } else if (status == 0) {
    const area *found = NULL;

    for (size_t i = 0u; i < sizeof(AREAS) / sizeof(AREAS[0]); ++i) {
      if (strncmp(req.path, AREAS[i].prefix, strlen(AREAS[i].prefix)) == 0) {
        found = &AREAS[i];
      }
    }

    if (found != NULL) {
      (void)found->serve(&call, req.path + strlen(found->prefix));
    } else {
      (void)pudn_http_respond_error(&req, 404);
    }
  }

  pudn_http_request_free(&req);
}

static void *http_main(void *arg) {
  http_job job = *(http_job *)arg;

  free(arg);
  serve_request(job.session, job.fd);
  (void)shutdown(job.fd, SHUT_WR);
  close(job.fd);
  atomic_fetch_sub(&job.session->http, 1u);
  sdk_session_thread_done(job.session);

  return NULL;
}

void *sdk_gateway_main(void *arg) {
  pudn_session *s = (pudn_session *)arg;

  while (!atomic_load(&s->stopping)) {
    struct pollfd pfd = { s->gateway_fd, POLLIN, 0 };

    if (poll(&pfd, 1u, SDK_TICK_MS) <= 0) {
      continue;
    }

    int fd = accept(s->gateway_fd, NULL, NULL);

    if (fd < 0) {
      usleep(10000);
      continue;
    }

    http_job *job = (http_job *)malloc(sizeof(*job));
    int admitted = atomic_fetch_add(&s->http, 1u) < SDK_MAX_HTTP;

    if (job != NULL) {
      job->session = s;
      job->fd = fd;
    }

    if (job == NULL || !admitted || !sdk_session_spawn(s, http_main, job)) {
      atomic_fetch_sub(&s->http, 1u);
      free(job);
      close(fd);
    }
  }

  sdk_session_thread_done(s);

  return NULL;
}
