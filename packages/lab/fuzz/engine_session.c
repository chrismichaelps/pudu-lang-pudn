/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The session here has no threads and no ports, so it calls nobody, and what
 * it does depends on the input alone. Everything it writes stays in the folder
 * that the laboratory names in FUZZ_FOLDER.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "channel.h"
#include "drop.h"
#include "engine.h"
#include "engine_session.h"
#include "harness.h"

#define PATH_BYTES 1024u
#define BLOCK 1024u
#define WORDS 6u
#define WORD_BYTES 2048u
#define FRAME_HEAD 3u

static char g_folder[PATH_BYTES];

static void must(int condition, const char *what) {
  if (!condition) {
    fprintf(stderr, "the target cannot be prepared: %s\n", what);
    exit(2);
  }
}

static void in_folder(const char *leaf, char out[PATH_BYTES]) {
  must(snprintf(out, PATH_BYTES, "%s/%s", g_folder, leaf) < (int)PATH_BYTES, "a long path");
}

static void write_kept(const char *leaf, const uint8_t *data, size_t len) {
  char path[PATH_BYTES];

  in_folder(leaf, path);

  FILE *fp = fopen(path, "wb");

  must(fp != NULL && fwrite(data, 1u, len, fp) == len && fclose(fp) == 0, path);
}

static void drop_kept(const char *leaf) {
  char path[PATH_BYTES];

  in_folder(leaf, path);
  (void)unlink(path);
}

static void prepare_folder(void) {
  const char *given = getenv("FUZZ_FOLDER");
  char here[PATH_BYTES / 2u];

  if (g_folder[0] != '\0') {
    return;
  }

  must(given != NULL || getcwd(here, sizeof(here)) != NULL, "no folder");
  must(snprintf(g_folder, sizeof(g_folder), "%s/engine-state", given != NULL ? given : here) < (int)sizeof(g_folder), "a long path");

  char descriptors[PATH_BYTES];

  in_folder("descriptors", descriptors);
  must(sdk_make_folder(descriptors) == PUDN_SDK_OK, descriptors);
}

/* A session that was never started */
static pudn_session *new_session(void) {
  pudn_session *s = (pudn_session *)calloc(1u, sizeof(*s));

  prepare_folder();
  must(s != NULL, "no memory");
  pthread_mutex_init(&s->lock, NULL);
  pthread_mutex_init(&s->save_lock, NULL);
  pthread_mutex_init(&s->pace_lock, NULL);
  pthread_cond_init(&s->idle, NULL);
  sdk_gate_init(&s->gate);
  s->lock_fd = -1;
  s->peer_fd = -1;
  s->gateway_fd = -1;
  s->local_only = 1;
  s->no_discovery = 1;
  s->state_dir = sdk_strdup(g_folder);
  s->download_dir = sdk_strdup(g_folder);
  s->activity = sdk_activity_open();
  must(s->state_dir != NULL && s->download_dir != NULL && s->activity != NULL, "no memory");

  return s;
}

static void free_session(pudn_session *s) {
  sdk_channels_close(s);
  sdk_drops_close(s);

  while (s->objects != NULL) {
    sdk_object *o = s->objects;

    s->objects = o->next;
    sdk_object_free(o);
  }

  sdk_activity_free(s->activity);
  free(s->state_dir);
  free(s->download_dir);
  sdk_gate_destroy(&s->gate);
  pthread_cond_destroy(&s->idle);
  pthread_mutex_destroy(&s->pace_lock);
  pthread_mutex_destroy(&s->save_lock);
  pthread_mutex_destroy(&s->lock);
  free(s);
}

static void forget_kept(void) {
  static const char *const LEAVES[] = { "session.json", "session.json.damaged", "drop.json", "drop.json.damaged", "channels.json", "channels.json.damaged" };

  prepare_folder();

  for (size_t i = 0u; i < sizeof(LEAVES) / sizeof(LEAVES[0]); ++i) {
    drop_kept(LEAVES[i]);
  }
}

#define KEPT_ID "0123456789abcdef"

static pudn_buf g_descriptor;    /* Of the one object that these sessions have */
static pudn_buf g_list;

static void make_kept(void) {
  static const uint8_t CONTENT[BLOCK * 2u + 7u] = { 1u, 2u, 3u };
  char path[PATH_BYTES];
  char digest[65];
  pudn_descriptor *desc = NULL;
  pudn_publish_options options;

  memset(&options, 0, sizeof(options));
  options.block_size = BLOCK;
  write_kept("content.bin", CONTENT, sizeof(CONTENT));
  in_folder("content.bin", path);
  must(pudn_publish_build(path, &options, &desc) == PUDN_PLAYER_OK, "the object");
  must(pudn_descriptor_encode(desc, &g_descriptor) == PUDN_PLAYER_OK, "the descriptor");
  must(pudn_secure_sha256_hex((const uint8_t *)g_descriptor.data, g_descriptor.len, digest) == PUDN_PLAYER_OK, "the digest");
  pudn_buf_printf(&g_list, "{\"version\":1,\"objects\":[{\"id\":\"0123456789abcdef\",\"link\":\"pudn://v1/pudn:obj:v1:sha256-v1:%s?root=%s&meta=%s\",\"path\":", desc->merkle_root, desc->merkle_root, digest);
  pudn_buf_json(&g_list, path);
  pudn_buf_text(&g_list, "}]}");
  must(!g_list.failed, "no memory");
  pudn_descriptor_free(desc);
}

/* An input before this one may have taken it away */
static void put_kept(void) {
  prepare_folder();

  if (g_list.data == NULL) {
    make_kept();
  }

  write_kept("descriptors/" KEPT_ID ".pudn", (const uint8_t *)g_descriptor.data, g_descriptor.len);
}

/* What the disk held */

static pudn_session *back_from_disk(void) {
  pudn_session *s = new_session();

  PROMISE(sdk_persist_load(s) == PUDN_SDK_OK);
  PROMISE(sdk_drops_open(s) == PUDN_SDK_OK);
  PROMISE(sdk_channels_open(s) == PUDN_SDK_OK);

  return s;
}

/* What was understood is saved, and understood again in the same way */
static void restore(const char *leaf, const uint8_t *data, size_t len, int32_t (*tell)(pudn_session *s, char **out)) {
  char *first = NULL;
  char *second = NULL;

  forget_kept();
  put_kept();
  write_kept(leaf, data, len);

  pudn_session *s = back_from_disk();

  PROMISE(tell(s, &first) == PUDN_SDK_OK);

  uint32_t count = s->object_count;

  if (sdk_persist_save(s) == PUDN_SDK_OK) {
    s->drops->dirty = 1;
    s->channels->dirty = 1;
    free_session(s);
    s = back_from_disk();
    PROMISE(s->object_count == count);
    PROMISE(tell(s, &second) == PUDN_SDK_OK);
  }

  free_session(s);
  pudn_sdk_free(first);
  pudn_sdk_free(second);
}

void fuzz_kept_objects(const uint8_t *data, size_t len) { restore("session.json", data, len, pudn_session_objects_json); }

void fuzz_kept_drops(const uint8_t *data, size_t len) { restore("drop.json", data, len, pudn_session_drops_json); }

void fuzz_kept_channels(const uint8_t *data, size_t len) { restore("channels.json", data, len, pudn_session_channels_json); }

/* What is read has one form only, and nobody without the key can write it */
void fuzz_notice(const uint8_t *data, size_t len) {
  static const uint8_t SEED[32] = { 7u };
  uint8_t again[NOTICE_MOST_BYTES];
  notice first;
  notice second;

  if (!notice_read(data, len, &first)) {
    return;
  }

  second = first;

  size_t size = notice_sign(&second, SEED, again);

  /* The key is another one, and with it the signature */
  PROMISE(size == len && again[0] == data[0] && memcmp(again + 33u, data + 33u, len - 33u - NOTICE_SEAL_BYTES) == 0);
  PROMISE(notice_read(again, size, &second) && second.number == first.number && strcmp(second.root, first.root) == 0 && strcmp(second.name, first.name) == 0);
  PROMISE(notice_is_signed(again, size));
  PROMISE(!notice_beats(data, len, data, len));
  PROMISE(memcmp(again, data, len) == 0 || notice_beats(again, size, data, len) != notice_beats(data, len, again, size));
}

/* Whatever the list of changed bytes says, it changes only bytes that are there */
void fuzz_edits(const uint8_t *data, size_t len) {
  enum { TOTAL = 256 };

  char path[PATH_BYTES];
  sdk_edits *edits = NULL;
  uint8_t *all = (uint8_t *)calloc(1u, TOTAL);
  uint8_t *part = (uint8_t *)calloc(1u, TOTAL / 2u);

  prepare_folder();
  write_kept("some.edits", data, len);
  in_folder("some.edits", path);
  must(all != NULL && part != NULL, "no memory");

  if (sdk_edits_load(path, TOTAL, &edits) == PUDN_SDK_OK) {
    sdk_edits_apply(edits, 0u, all, TOTAL);
    sdk_edits_apply(edits, TOTAL / 4u, part, TOTAL / 2u);
    PROMISE(memcmp(all + TOTAL / 4u, part, TOTAL / 2u) == 0);
    sdk_edits_free(edits);
  }

  free(all);
  free(part);
}

/* One session for all inputs, with one small object that it has */

typedef struct {
  pudn_session *session;
  sdk_object *object;
  char places[2][65];            /* Of a box, and of a circle of devices */
} house;

/* With this flag every transfer that a call begins ends at once, before it calls anybody */
static void let_transfers_end(pudn_session *s) {
  pthread_mutex_lock(&s->lock);

  while (s->threads > 0u) {
    pthread_cond_wait(&s->idle, &s->lock);
  }

  pthread_mutex_unlock(&s->lock);
}

static house *at_home(void) {
  static house home = { NULL, NULL, { "", "" } };

  if (home.session == NULL) {
    forget_kept();
    put_kept();
    write_kept("session.json", (const uint8_t *)g_list.data, g_list.len);
    home.session = back_from_disk();
    home.object = home.session->objects;
    must(home.object != NULL && home.object->desc != NULL, "the object did not come back");
    home.object->state = PUDN_STATE_SEEDING;
  }

  return &home;
}

/* Places take long to open, so only the target that needs them has them */
static const char *place_of(house *home, uint32_t which) {
  static const char *const ASKS[2] = { "{\"way\":\"take\",\"uses\":0,\"lifetime\":0}", "{\"way\":\"meet\",\"uses\":0,\"lifetime\":0}" };
  char *told = NULL;

  if (home->places[which][0] == '\0') {
    must(pudn_session_drop(home->session, "open", ASKS[which], &told) == PUDN_SDK_OK && home->session->places != NULL, "a place");
    memcpy(home->places[which], home->session->places->link.root_hex, sizeof(home->places[which]));
    pudn_sdk_free(told);
  }

  return home->places[which];
}

static void forget_learned(house *home) {
  pthread_mutex_lock(&home->object->lock);
  home->object->peer_count = 0u;
  pthread_mutex_unlock(&home->object->lock);
}

/* The other end of a sealed line. The input is what it says: a kind, a length in two bytes, and as many bytes. */

typedef struct {
  int fd;
  int answers;                   /* 1 when it was called, 0 when it calls */
  const char *root;
  const uint8_t *data;
  size_t len;
} speaker;

static int32_t only_root(void *user, uint32_t index, char out[65]) {
  if (index == 0u) {
    memcpy(out, (const char *)user, 65u);
  }

  return index == 0u;
}

static void *speak(void *arg) {
  const speaker *it = (const speaker *)arg;
  pudn_secure_conn conn;
  char root[65];
  uint8_t rest[512];

  memcpy(root, it->root, sizeof(root));

  int32_t rc = it->answers ? pudn_secure_handshake_server(it->fd, SDK_CAPS, only_root, root, &conn) : pudn_secure_handshake_client(it->fd, SDK_CAPS, root, &conn);

  for (size_t at = 0u; rc == PUDN_PLAYER_OK && at + FRAME_HEAD <= it->len;) {
    size_t take = (size_t)it->data[at + 1u] << 8 | it->data[at + 2u];
    size_t left = it->len - at - FRAME_HEAD;

    take = take < left ? take : left;
    rc = pudn_secure_send_frame(&conn, it->data[at], it->data + at + FRAME_HEAD, take);
    at += FRAME_HEAD + take;
  }

  (void)shutdown(it->fd, SHUT_WR);

  while (recv(it->fd, rest, sizeof(rest), 0) > 0) {
  }

  return NULL;
}

/* Two ends of a line on this computer, closed without leaving anything behind */
static void open_line(int fds[2]) {
  static int listener = -1;
  static struct sockaddr_in at;
  static const struct linger AT_ONCE = { 1, 0 };
  socklen_t size = sizeof(at);

  if (listener < 0) {
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    must(listener >= 0 && bind(listener, (const struct sockaddr *)&at, sizeof(at)) == 0 && listen(listener, 4) == 0, "a port");
    must(getsockname(listener, (struct sockaddr *)&at, &size) == 0, "a port");
  }

  fds[0] = socket(AF_INET, SOCK_STREAM, 0);
  must(fds[0] >= 0 && connect(fds[0], (const struct sockaddr *)&at, sizeof(at)) == 0, "a line");
  fds[1] = accept(listener, NULL, NULL);
  must(fds[1] >= 0, "a line");

  for (int i = 0; i < 2; ++i) {
    pudn_net_no_sigpipe(fds[i]);
    must(setsockopt(fds[i], SOL_SOCKET, SO_LINGER, &AT_ONCE, sizeof(AT_ONCE)) == 0, "a line");
  }
}

static void serve(house *home, const char *root, const uint8_t *data, size_t len) {
  static const uint8_t NOWHERE[16] = { 0u };
  int fds[2];
  pthread_t thread;

  open_line(fds);

  speaker caller = { fds[1], 0, root, data, len };
  sdk_pass pass = sdk_gate_enter(&home->session->gate, fds[0], NOWHERE, sdk_now_ms());

  must(pthread_create(&thread, NULL, speak, &caller) == 0, "a thread");
  sdk_peer_serve(home->session, fds[0], 1, pass);
  pthread_join(thread, NULL);
  close(fds[1]);
}

/* Asked for one object by somebody who has the link */
void fuzz_requests(const uint8_t *data, size_t len) {
  house *home = at_home();

  serve(home, home->object->link.root_hex, data, len);
  PROMISE(home->object->state == PUDN_STATE_SEEDING && home->object->done_blocks == home->object->desc->block_count);
  forget_learned(home);
}

/* Spoken to by a guest. The first byte says whether it comes to the box or to the circle. */
void fuzz_talk(const uint8_t *data, size_t len) {
  house *home = at_home();

  if (len > 0u) {
    serve(home, place_of(home, data[0] & 1u), data + 1, len - 1u);
    PROMISE(home->session->object_count == 1u);
  }
}

/* Answered by somebody who was asked for an object */
void fuzz_replies(const uint8_t *data, size_t len) {
  house *home = at_home();
  const sdk_peer peer = { .kind = PEER_DIRECT };
  uint8_t map[8] = { 0u };
  uint8_t kind = 0u;
  uint8_t *block = (uint8_t *)malloc(BLOCK);
  char *json = NULL;
  size_t got = 0u;
  int fds[2];
  pthread_t thread;
  pudn_secure_conn conn;

  must(block != NULL, "no memory");
  open_line(fds);

  speaker called = { fds[1], 1, home->object->link.root_hex, data, len };

  must(pthread_create(&thread, NULL, speak, &called) == 0, "a thread");

  if (pudn_secure_handshake_client(fds[0], SDK_CAPS, home->object->link.root_hex, &conn) == PUDN_PLAYER_OK) {
    /* Without a description it goes on to the greeting, as with a link that was open before */
    if (len > 0u && data[0] == PUDN_WIRE_DESC && sdk_peer_descriptor(home->object, &peer, &conn, &json, &got) == PUDN_SDK_OK) {
      PROMISE(strlen(json) == got);
    }

    if (sdk_peer_hear(home->object, &conn, PEER_DIRECT, map, sizeof(map)) == PUDN_SDK_OK && pudn_secure_recv_frame(&conn, &kind, block, BLOCK, &got) == PUDN_PLAYER_OK) {
      PROMISE(got <= BLOCK);
    }
  }

  close(fds[0]);
  pthread_join(thread, NULL);
  close(fds[1]);
  free(json);
  free(block);
  forget_learned(home);
}

/* Calls from other languages: a number for the call, then its words, each up to a zero */

typedef struct {
  pudn_session *session;
  char words[WORDS][WORD_BYTES];
  int64_t number;
  char *told;
} call;

static void add_link(call *c) {
  (void)pudn_session_add_flat(c->session, PUDN_SOURCE_LINK, c->words[0], c->words[1], c->number, 0, c->words[2], 1, (int32_t)c->number, &c->told);
}

static void add_descriptor(call *c) {
  (void)pudn_session_add_flat(c->session, PUDN_SOURCE_DESCRIPTOR, c->words[0], c->words[1], 0, (int32_t)c->number, c->words[2], 1, 0, &c->told);
}

static void add_peer(call *c) { (void)pudn_session_add_peer(c->session, c->words[0], c->words[1]); }

static void add_source(call *c) { (void)pudn_session_add_source(c->session, c->words[0], c->words[1]); }

static void choose(call *c) {
  const uint32_t files[2] = { (uint32_t)c->number, 0u };

  (void)pudn_session_select(c->session, c->words[0], files, (uint32_t)c->number % 3u);
}

static void read_some(call *c) {
  uint8_t *out = (uint8_t *)malloc(BLOCK);

  must(out != NULL, "no memory");
  (void)pudn_session_read(c->session, c->words[0], (uint64_t)c->number, BLOCK, out);
  free(out);
}

static void stream(call *c) { (void)pudn_session_stream_url(c->session, c->words[0], c->words[1], &c->told); }

static void files(call *c) { (void)pudn_session_files_json(c->session, c->words[0], &c->told); }

static void describe(call *c) { (void)pudn_session_descriptor(c->session, c->words[0], &c->told); }

static void share(call *c) { (void)pudn_session_share_link(c->session, c->words[0], &c->told); }

static void watch(call *c) { (void)pudn_session_activity_json(c->session, (uint64_t)c->number, c->words[0], &c->told); }

static void take_away(call *c) {
  if (strcmp(c->words[0], KEPT_ID) != 0) {
    (void)pudn_session_remove(c->session, c->words[0], 0);
  }
}

/* Those that open a place take a second to make its key, so they are left out */
static void speak_of_drops(call *c) {
  static const char *const ACTIONS[] = { "answer", "close", "contact", "forget", "name", "nothing" };

  (void)pudn_session_drop(c->session, ACTIONS[(uint64_t)c->number % (sizeof(ACTIONS) / sizeof(ACTIONS[0]))], c->words[0], &c->told);
}

static void speak_of_channels(call *c) {
  static const char *const ACTIONS[] = { "open", "publish", "withdraw", "end", "secret", "follow", "change", "fetch", "check", "forget", "nothing" };

  (void)pudn_session_channel(c->session, ACTIONS[(uint64_t)c->number % (sizeof(ACTIONS) / sizeof(ACTIONS[0]))], c->words[0], &c->told);
}

static void channels(call *c) { (void)pudn_session_channels_json(c->session, &c->told); }

static void drops(call *c) { (void)pudn_session_drops_json(c->session, &c->told); }

static void (*const CALLS[])(call *c) = {
  add_link, add_descriptor, add_peer, add_source, choose, read_some, stream, files, describe, share, watch, take_away, speak_of_drops, drops, speak_of_channels, channels
};

static void leave_one(pudn_session *s) {
  uint32_t count = 0u;
  pudn_object_info list[16];

  must(pudn_session_list(s, list, 16u, &count) == PUDN_SDK_OK, "the list");

  for (uint32_t i = 0u; i < count && i < 16u; ++i) {
    if (strcmp(list[i].id, KEPT_ID) != 0) {
      PROMISE(pudn_session_remove(s, list[i].id, 0) == PUDN_SDK_OK);
    }
  }
}

void fuzz_calls(const uint8_t *data, size_t len) {
  house *home = at_home();
  call *c = (call *)calloc(1u, sizeof(*c));
  size_t at = 0u;

  must(c != NULL, "no memory");
  atomic_store(&home->session->stopping, 1);

  for (uint32_t made = 0u; made < 8u && at + 9u <= len; ++made) {
    uint8_t which = data[at++];
    uint64_t number = 0u;

    for (uint32_t i = 0u; i < 8u; ++i) {
      number = number << 8 | data[at++];
    }

    memset(c, 0, sizeof(*c));
    c->session = home->session;
    c->number = (int64_t)number;

    for (uint32_t w = 0u; w < 3u && at < len; ++w) {
      const uint8_t *end = (const uint8_t *)memchr(data + at, 0, len - at);
      size_t size = end != NULL ? (size_t)(end - data) - at : len - at;

      memcpy(c->words[w], data + at, size < WORD_BYTES ? size : WORD_BYTES - 1u);
      at += size + (end != NULL ? 1u : 0u);
    }

    CALLS[which % (sizeof(CALLS) / sizeof(CALLS[0]))](c);
    pudn_sdk_free(c->told);
  }

  free(c);
  let_transfers_end(home->session);
  leave_one(home->session);
  forget_learned(home);
}
