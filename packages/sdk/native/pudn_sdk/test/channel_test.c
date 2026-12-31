/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Channels: what a notice may say and who may say it, and whole sessions that
 * publish, follow, go away and come back over loopback.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "channel.h"

#define WAIT_MS 60000u

static char g_root[512];
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { \
  fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

static const uint8_t SEED[32] = { 7u, 1u, 2u, 3u };
static const uint8_t OTHER_SEED[32] = { 9u, 9u };

static void write_file(const char *leaf, size_t len, unsigned seed) {
  char *path = sdk_join(g_root, leaf);
  FILE *fp = path != NULL ? fopen(path, "wb") : NULL;

  CHECK(fp != NULL);

  for (size_t i = 0u; i < len; ++i) {
    seed = seed * 1664525u + 1013904223u;
    fputc((int)(seed >> 24), fp);
  }

  CHECK(fclose(fp) == 0);
  free(path);
}

static pudn_session *start(const char *name, const char *relay) {
  char state[600];
  char downloads[600];
  pudn_session *s = NULL;

  snprintf(state, sizeof(state), "%s/%s-state", g_root, name);
  snprintf(downloads, sizeof(downloads), "%s/%s-downloads", g_root, name);

  pudn_session_options options = { state, downloads, 0u, 0u, 1, 1, NULL, relay, 0u, 0u, NULL };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);

  return s;
}

/* One request, with ' for the quotes of JSON and ^ for the folder of the test */
static int32_t ask(pudn_session *s, char **out, const char *action, const char *format, ...) {
  char text[4096];
  pudn_buf request = { NULL, 0u, 0u, 0 };
  char *ignored = NULL;
  va_list args;

  va_start(args, format);
  CHECK(vsnprintf(text, sizeof(text), format, args) < (int)sizeof(text));
  va_end(args);

  for (const char *p = text; *p != '\0'; ++p) {
    pudn_buf_text(&request, *p == '^' ? g_root : "");
    pudn_buf_put(&request, *p == '\'' ? "\"" : p, *p != '^');
  }

  int32_t rc = pudn_session_channel(s, action, request.data, out != NULL ? out : &ignored);

  free(ignored);
  pudn_buf_free(&request);

  return rc;
}

static char *member(char *json, const char *key) {
  pudn_json_doc *doc = pudn_json_parse(json, strlen(json));

  CHECK(doc != NULL);

  const char *value = pudn_json_str(doc, pudn_json_root(doc), key);
  char *copy = sdk_strdup(value != NULL ? value : "");

  pudn_json_free(doc);
  free(json);

  return copy;
}

typedef struct {
  char state[16];
  char title[64];
  char object[PUDN_SDK_ID_BYTES];
  char error[96];
  char link[2048];
  char name[80];
  uint64_t number;
  uint64_t checked;
  int own;
  int conflict;
} seen;

static void copy_text(char *out, size_t cap, const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  const char *value = pudn_json_str(doc, node, key);

  snprintf(out, cap, "%s", value != NULL ? value : "");
}

static int look(pudn_session *s, const char *key, seen *out) {
  char *text = NULL;
  int found = 0;

  memset(out, 0, sizeof(*out));
  CHECK(pudn_session_channels_json(s, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  CHECK(doc != NULL);

  for (const pudn_json_node *c = pudn_json_first(doc, pudn_json_get(doc, pudn_json_root(doc), "channels")); c != NULL; c = pudn_json_next(doc, c)) {
    if (strcmp(pudn_json_str(doc, c, "key"), key) == 0) {
      found = 1;
      copy_text(out->state, sizeof(out->state), doc, c, "state");
      copy_text(out->title, sizeof(out->title), doc, c, "title");
      copy_text(out->object, sizeof(out->object), doc, c, "object");
      copy_text(out->error, sizeof(out->error), doc, c, "error");
      copy_text(out->link, sizeof(out->link), doc, c, "link");
      copy_text(out->name, sizeof(out->name), doc, c, "name");
      (void)pudn_json_u64(doc, c, "number", &out->number);
      (void)pudn_json_u64(doc, c, "checked", &out->checked);
      out->own = pudn_json_bool(doc, c, "own", 0);
      out->conflict = pudn_json_bool(doc, c, "conflict", 0);
    }
  }

  pudn_json_free(doc);
  free(text);

  return found;
}

/* Until the channel is in this state with this title, when one is given */
static seen wait_for(pudn_session *s, const char *key, const char *state, const char *title) {
  seen now;

  for (uint32_t waited = 0u; waited < WAIT_MS; waited += 50u) {
    if (look(s, key, &now) && strcmp(now.state, state) == 0 && (title == NULL || strcmp(now.title, title) == 0)) {
      ++g_checks;

      return now;
    }

    usleep(50000);
  }

  fprintf(stderr, "Waited for %s %s, found %s %s (%s)\n", state, title != NULL ? title : "", now.state, now.title, now.error);
  CHECK(!"the channel never got there");

  return now;
}

static void wait_object(pudn_session *s, const char *key, int32_t state) {
  pudn_object_info info;
  seen now;

  memset(&info, 0, sizeof(info));

  for (uint32_t waited = 0u; waited < WAIT_MS; waited += 50u) {
    if (look(s, key, &now) && now.object[0] != '\0' && pudn_session_info(s, now.object, &info) == PUDN_SDK_OK && info.state == state) {
      ++g_checks;

      return;
    }

    usleep(50000);
  }

  fprintf(stderr, "Object %s is %s and not %s: %s %s\n", now.object, pudn_state_name(info.state), pudn_state_name(state), info.error, now.error);
  CHECK(!"the object never got there");
}

static int has_file(const char *name, const char *leaf) {
  char path[700];

  snprintf(path, sizeof(path), "%s/%s-downloads/%s", g_root, name, leaf);

  return access(path, F_OK) == 0;
}

/* A channel with a first object, and its key */
static char *open_channel(pudn_session *s, const char *leaf) {
  char *told = NULL;

  CHECK(ask(s, &told, "open", "{'name':'News','path':'^/%s'}", leaf) == PUDN_SDK_OK);

  char *key = member(told, "key");

  (void)wait_for(s, key, "current", leaf);

  return key;
}

static notice example(uint64_t number) {
  notice n;
  uint64_t now = (uint64_t)time(NULL);

  memset(&n, 0, sizeof(n));
  n.kind = NOTICE_CURRENT;
  n.number = number;
  n.issued = now;
  n.expires = now + 3600u;
  memset(n.root, 'a', 64u);
  n.bytes = 5u;
  n.files = 1u;
  snprintf(n.name, sizeof(n.name), "example.bin");
  snprintf(n.label, sizeof(n.label), "Example");

  return n;
}

static void test_words(void) {
  uint8_t bytes[NOTICE_MOST_BYTES], again[NOTICE_MOST_BYTES];
  notice n = example(5u), back;
  size_t len = notice_sign(&n, SEED, bytes);

  CHECK(len > 0u && notice_read(bytes, len, &back) && notice_is_signed(bytes, len));
  CHECK(strcmp(back.name, n.name) == 0 && strcmp(back.root, n.root) == 0 && back.expires == n.expires);
  CHECK(notice_sign(&back, SEED, again) == len && memcmp(bytes, again, len) == 0);

  for (size_t i = 0u; i < len; ++i) { /* Not one bit may change */
    memcpy(again, bytes, len);
    again[i] ^= (uint8_t)(1u << (i % 8u));
    CHECK(!notice_read(again, len, &back) || !notice_is_signed(again, len));
    CHECK(!notice_read(bytes, i, &back) || !notice_is_signed(bytes, i));
  }

  /* The same signature written in another way would be a second notice that nobody signed */
  static const uint8_t ORDER[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10 };
  unsigned carry = 0u;

  memcpy(again, bytes, len);

  for (size_t i = 0u; i < 32u; ++i) {
    carry += (unsigned)again[len - 32u + i] + ORDER[i];
    again[len - 32u + i] = (uint8_t)carry;
    carry >>= 8;
  }

  CHECK(!notice_is_signed(again, len));
}

/* Every kind says what it has to, and nothing more */
static void test_rules(void) {
  uint8_t bytes[NOTICE_MOST_BYTES];
  notice n = example(1u);
#define REFUSED(change) do { n = example(1u); change; CHECK(notice_sign(&n, SEED, bytes) == 0u); } while (0)
  REFUSED(n.kind = (notice_kind)0);
  REFUSED(n.kind = (notice_kind)4);
  REFUSED(n.kind = NOTICE_WITHDRAWN);
  REFUSED(n.kind = NOTICE_ENDED);
  REFUSED(n.number = 0u);
  REFUSED(n.number = NOTICE_MOST_NUMBER + 1u);
  REFUSED(n.expires = n.issued);
  REFUSED(n.expires = n.issued + NOTICE_LONGEST_S + 1u);
  REFUSED(n.root[0] = '\0');
  REFUSED(n.root[0] = 'g');
  REFUSED(n.files = 0u);
  REFUSED(n.name[0] = '\0');
  REFUSED(snprintf(n.name, sizeof(n.name), "\xff"));
#undef REFUSED
  n = example(1u);
  memset(n.name, 'n', sizeof(n.name) - 1u);
  memset(n.label, 'l', sizeof(n.label) - 1u);

  size_t len = notice_sign(&n, SEED, bytes);

  CHECK(len > 0u && len <= NOTICE_MOST_BYTES && notice_read(bytes, len, &n) && notice_is_signed(bytes, len));
}

static size_t bare(notice_kind kind, uint64_t number, uint8_t out[NOTICE_MOST_BYTES]) {
  notice n;

  memset(&n, 0, sizeof(n));
  n.kind = kind;
  n.number = number;
  n.issued = (uint64_t)time(NULL);

  if (kind == NOTICE_WITHDRAWN) {
    memset(n.root, 'a', 64u);
  }

  size_t len = notice_sign(&n, SEED, out);

  CHECK(len > 0u);

  return len;
}

static void test_order(void) {
  uint8_t low[NOTICE_MOST_BYTES], high[NOTICE_MOST_BYTES], twin[NOTICE_MOST_BYTES], end[NOTICE_MOST_BYTES], back[NOTICE_MOST_BYTES];
  notice a = example(255u), b = example(256u), c = example(256u);

  c.bytes = 6u;

  size_t low_len = notice_sign(&a, SEED, low), high_len = notice_sign(&b, SEED, high), twin_len = notice_sign(&c, SEED, twin);
  size_t end_len = bare(NOTICE_ENDED, 1u, end), back_len = bare(NOTICE_WITHDRAWN, 257u, back);

  CHECK(notice_beats(high, high_len, low, low_len) && !notice_beats(low, low_len, high, high_len));
  CHECK(notice_beats(back, back_len, high, high_len) && !notice_beats(high, high_len, back, back_len));
  CHECK(notice_beats(end, end_len, back, back_len) && !notice_beats(back, back_len, end, end_len));
  CHECK(notice_beats(twin, twin_len, high, high_len) != notice_beats(high, high_len, twin, twin_len));
  CHECK(!notice_beats(high, high_len, high, high_len));
}

/* Show a session a notice as a stranger at the place would. Returns the length of the answer. */
static size_t tell(pudn_session *s, const char *key, const uint8_t *bytes, size_t len) {
  uint8_t shown[CHANNEL_FRAME_BYTES] = { 1u };
  uint8_t answer[SDK_CHANNEL_ANSWER_BYTES];
  char root[65];

  CHECK(notice_place(key, root));
  memcpy(shown + CHANNEL_MARK_BYTES, bytes, len);

  return sdk_channel_answer(s, root, shown, CHANNEL_MARK_BYTES + len, answer);
}

static void test_judging(void) {
  uint8_t bytes[NOTICE_MOST_BYTES], other[NOTICE_MOST_BYTES], twin[NOTICE_MOST_BYTES];
  pudn_session *s = start("judge", NULL);
  notice n = example(50u);
  seen now;
  size_t len = notice_sign(&n, SEED, bytes);
  char key[65];

  memcpy(key, n.key, sizeof(key));
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s?at=40','get':false}", key) == PUDN_SDK_OK);
  CHECK(look(s, key, &now) && strcmp(now.state, "seeking") == 0);
  CHECK(tell(s, key, bytes, 0u) == CHANNEL_MARK_BYTES); /* Nothing yet, and it says so */

  notice early = example(39u);
  size_t early_len = notice_sign(&early, SEED, other);

  CHECK(tell(s, key, other, early_len) == CHANNEL_MARK_BYTES); /* The link knew better */
  CHECK(look(s, key, &now) && strcmp(now.state, "seeking") == 0);

  early_len = bare(NOTICE_WITHDRAWN, 39u, other);
  CHECK(tell(s, key, other, early_len) == CHANNEL_MARK_BYTES);
  CHECK(look(s, key, &now) && strcmp(now.state, "seeking") == 0);

  notice foreign = example(60u);
  size_t foreign_len = notice_sign(&foreign, OTHER_SEED, other);

  CHECK(tell(s, key, other, foreign_len) == 0u);
  memcpy(other + 1, bytes + 1, 32u); /* Under the right name, but not signed by it */
  CHECK(tell(s, key, other, foreign_len) == 0u);

  CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + len);
  CHECK(look(s, key, &now) && strcmp(now.state, "current") == 0 && now.number == 50u && strcmp(now.name, "Example") == 0 && !now.conflict);
  CHECK(tell(s, key, bytes, 0u) == CHANNEL_MARK_BYTES + len);

  notice older = example(49u);
  size_t older_len = notice_sign(&older, SEED, other);

  CHECK(tell(s, key, other, older_len) == CHANNEL_MARK_BYTES + len); /* Gets the newer one back */
  CHECK(look(s, key, &now) && now.number == 50u);

  notice second = example(50u);

  second.bytes = 6u;

  size_t twin_len = notice_sign(&second, SEED, twin);

  CHECK(tell(s, key, twin, twin_len) > 0u);
  CHECK(look(s, key, &now) && now.conflict && now.number == 50u);

  notice past = example(70u);

  past.issued -= 7200u;
  past.expires = past.issued + 60u;

  size_t past_len = notice_sign(&past, SEED, other);

  CHECK(tell(s, key, other, past_len) > 0u);
  CHECK(look(s, key, &now) && strcmp(now.state, "stale") == 0 && now.number == 70u);
  pudn_session_close(s);

  s = start("judge", NULL); /* What was seen is not forgotten */
  CHECK(look(s, key, &now) && now.number == 70u && now.conflict);
  CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + past_len);

  size_t end_len = bare(NOTICE_ENDED, 1u, other);

  CHECK(tell(s, key, other, end_len) == CHANNEL_MARK_BYTES + end_len);

  notice late = example(NOTICE_MOST_NUMBER);
  size_t late_len = notice_sign(&late, SEED, twin);

  CHECK(tell(s, key, twin, late_len) == CHANNEL_MARK_BYTES + end_len);
  CHECK(look(s, key, &now) && strcmp(now.state, "ended") == 0);
  pudn_session_close(s);
}

/* A link to a channel that is known raises what counts as current, within what a clock can tell */
static void test_newer_link(void) {
  uint8_t bytes[NOTICE_MOST_BYTES];
  pudn_session *s = start("newer", NULL);
  uint64_t base = (uint64_t)time(NULL) * 1000u;
  notice n = example(base);
  seen now;
  size_t len = notice_sign(&n, SEED, bytes);
  char key[65];

  memcpy(key, n.key, sizeof(key));
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s','get':false}", key) == PUDN_SDK_OK);
  CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + len);
  CHECK(look(s, key, &now) && strcmp(now.state, "current") == 0);
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s?at=%llu','get':false}", key, (unsigned long long)NOTICE_MOST_NUMBER) == PUDN_SDK_OK);
  CHECK(look(s, key, &now) && strcmp(now.state, "current") == 0);
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s?at=%llu','get':false}", key, (unsigned long long)base + 10u) == PUDN_SDK_OK);
  CHECK(look(s, key, &now) && strcmp(now.state, "stale") == 0);
  n = example(base + 5u);
  len = notice_sign(&n, SEED, bytes);
  (void)tell(s, key, bytes, len);
  CHECK(look(s, key, &now) && strcmp(now.state, "stale") == 0 && now.number == base);
  pudn_session_close(s);

  s = start("newer", NULL);
  CHECK(look(s, key, &now) && strcmp(now.state, "stale") == 0);
  n = example(base + 10u);
  len = notice_sign(&n, SEED, bytes);
  CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + len);
  CHECK(look(s, key, &now) && strcmp(now.state, "current") == 0 && now.number == base + 10u);

  /* A withdrawal counts whatever number a link claims */
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s?at=%llu','get':false}", key, (unsigned long long)base + 60000u) == PUDN_SDK_OK);
  len = bare(NOTICE_WITHDRAWN, base + 20u, bytes);
  CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + len);
  CHECK(look(s, key, &now) && strcmp(now.state, "withdrawn") == 0 && now.number == base + 20u);
  pudn_session_close(s);
}

/* Each object is withdrawn at the moment it appears here, and is stopped all the same */
static void test_withdrawn_at_once(void) {
  pudn_session *s = start("at-once", NULL);
  notice n = example(1u);
  uint8_t bytes[NOTICE_MOST_BYTES];
  char id[sizeof(PUDN_OBJECT_ID_PREFIX) + 64u];
  size_t len = notice_sign(&n, SEED, bytes);
  char key[65];

  memcpy(key, n.key, sizeof(key));
  CHECK(ask(s, NULL, "follow", "{'link':'pudn://channel/v1/%s'}", key) == PUDN_SDK_OK);

  for (uint32_t i = 0u; i < 30u; ++i) {
    pudn_object_info info;
    uint32_t waited = 0u;

    n = example(100u + 2u * i);
    snprintf(n.root + 60, 5u, "%04x", i);
    len = notice_sign(&n, SEED, bytes);
    snprintf(id, sizeof(id), "%s%s", PUDN_OBJECT_ID_PREFIX, n.root);
    CHECK(tell(s, key, bytes, len) > 0u);
    n.kind = NOTICE_WITHDRAWN;
    n.number++;
    n.expires = 0u;
    n.bytes = 0u;
    n.files = 0u;
    n.name[0] = '\0';
    len = notice_sign(&n, SEED, bytes);
    CHECK(len > 0u);

    while (pudn_session_info(s, id, &info) != PUDN_SDK_OK && waited++ < WAIT_MS * 10u) {
      usleep(100);
    }

    CHECK(tell(s, key, bytes, len) == CHANNEL_MARK_BYTES + len);

    for (waited = 0u; waited < WAIT_MS && (pudn_session_info(s, id, &info) != PUDN_SDK_OK || info.state != PUDN_STATE_PAUSED); waited += 20u) {
      usleep(20000);
    }

    CHECK(info.state == PUDN_STATE_PAUSED);
  }

  pudn_session_close(s);
}

/* From the first object to the end of the channel, with a stop in between */
static void test_life(void) {
  pudn_session *owner = start("owner", NULL);
  pudn_session *reader = start("reader", NULL);
  seen now;
  char *key = open_channel(owner, "v1.bin");

  CHECK(look(owner, key, &now) && now.own);
  CHECK(ask(reader, NULL, "follow", "{'link':'%s'}", now.link) == PUDN_SDK_OK);
  now = wait_for(reader, key, "current", "v1.bin");
  CHECK(!now.own && now.checked > 0u && strcmp(now.name, "News") == 0);
  wait_object(reader, key, PUDN_STATE_SEEDING);
  CHECK(has_file("reader", "v1.bin"));

  uint64_t first = now.number;

  CHECK(ask(owner, NULL, "publish", "{'channel':'%s','path':'^/v2.bin'}", key) == PUDN_SDK_OK);
  (void)wait_for(owner, key, "current", "v2.bin");
  CHECK(ask(reader, NULL, "check", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  now = wait_for(reader, key, "current", "v2.bin");
  CHECK(now.number > first);
  wait_object(reader, key, PUDN_STATE_SEEDING);
  CHECK(has_file("reader", "v2.bin") && has_file("reader", "v1.bin"));

  CHECK(ask(owner, NULL, "withdraw", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  CHECK(ask(owner, NULL, "withdraw", "{'channel':'%s'}", key) == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(ask(reader, NULL, "check", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  (void)wait_for(reader, key, "withdrawn", NULL);
  wait_object(reader, key, PUDN_STATE_PAUSED); /* It no longer passes it on, but the files stay */
  wait_object(owner, key, PUDN_STATE_PAUSED);
  CHECK(has_file("reader", "v2.bin"));
  pudn_session_close(reader);
  pudn_session_close(owner);

  owner = start("owner", NULL);
  reader = start("reader", NULL);
  CHECK(look(owner, key, &now) && now.own && strcmp(now.state, "withdrawn") == 0);
  CHECK(look(reader, key, &now) && strcmp(now.state, "withdrawn") == 0);
  CHECK(look(owner, key, &now));
  CHECK(ask(reader, NULL, "follow", "{'link':'%s'}", now.link) == PUDN_SDK_OK); /* The port is a new one */
  CHECK(ask(owner, NULL, "publish", "{'channel':'%s','path':'^/v2.bin'}", key) == PUDN_SDK_OK);
  (void)wait_for(owner, key, "current", "v2.bin");
  wait_object(owner, key, PUDN_STATE_SEEDING);
  CHECK(ask(reader, NULL, "check", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  (void)wait_for(reader, key, "current", "v2.bin");
  wait_object(reader, key, PUDN_STATE_SEEDING); /* What we stopped we also let go on */

  CHECK(ask(owner, NULL, "end", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  CHECK(ask(owner, NULL, "publish", "{'channel':'%s','path':'^/v1.bin'}", key) == PUDN_SDK_ERR_CANCELLED);
  CHECK(ask(reader, NULL, "check", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  (void)wait_for(reader, key, "ended", NULL);
  wait_object(reader, key, PUDN_STATE_PAUSED);
  CHECK(ask(owner, NULL, "forget", "{'channel':'%s'}", key) == PUDN_SDK_OK && !look(owner, key, &now));
  CHECK(ask(reader, NULL, "forget", "{'channel':'%s'}", key) == PUDN_SDK_OK && !look(reader, key, &now));
  free(key);
  pudn_session_close(reader);
  pudn_session_close(owner);
}

/* The owner is gone, and somebody new learns of the channel from another reader */
static void test_owner_away(void) {
  pudn_relay *relay = NULL;
  char at[64];
  seen now;

  CHECK(pudn_relay_open(0u, PUDN_REACH_QUIET, NULL, &relay) == PUDN_SDK_OK);
  snprintf(at, sizeof(at), "127.0.0.1:%u", (unsigned)pudn_relay_port(relay));

  pudn_session *owner = start("away-owner", at);
  pudn_session *early = start("away-early", NULL); /* Has no relay, and is met at the one of the link */
  char *key = open_channel(owner, "v1.bin");

  CHECK(look(owner, key, &now));

  char *way = strstr(now.link, "&peer=");

  CHECK(way != NULL && strstr(now.link, "&relay=") != NULL);
  *way = '\0';
  CHECK(ask(early, NULL, "follow", "{'link':'%s'}", now.link) == PUDN_SDK_OK);
  (void)wait_for(early, key, "current", "v1.bin");
  wait_object(early, key, PUDN_STATE_SEEDING);
  pudn_session_close(owner);

  pudn_session *late = start("away-late", NULL);

  CHECK(ask(late, NULL, "follow", "{'link':'%s'}", now.link) == PUDN_SDK_OK);
  (void)wait_for(late, key, "current", "v1.bin");
  wait_object(late, key, PUDN_STATE_SEEDING);
  CHECK(has_file("away-late", "v1.bin"));
  free(key);
  pudn_session_close(late);
  pudn_session_close(early);
  pudn_relay_close(relay);
}

/* The same key on a second device, which knows nothing of what the first one said */
static void test_kept_key(void) {
  char *told = NULL;
  seen now;
  pudn_session *first = start("key-first", NULL);
  char *key = open_channel(first, "v1.bin");

  CHECK(look(first, key, &now));

  uint64_t number = now.number;

  CHECK(ask(first, &told, "secret", "{'channel':'%s'}", key) == PUDN_SDK_OK);

  char *secret = member(told, "secret");

  CHECK(strlen(secret) == 64u);
  told = NULL;
  CHECK(pudn_session_channels_json(first, &told) == PUDN_SDK_OK && strstr(told, secret) == NULL);
  free(told);
  CHECK(ask(first, NULL, "open", "{'secret':'%s'}", secret) == PUDN_SDK_ERR_BUSY);

  pudn_session *second = start("key-second", NULL);

  CHECK(ask(second, NULL, "open", "{'secret':'%s','name':'News','path':'^/v2.bin'}", secret) == PUDN_SDK_OK);
  now = wait_for(second, key, "current", "v2.bin");
  CHECK(now.number > number);
  CHECK(ask(first, NULL, "follow", "{'link':'%s'}", now.link) == PUDN_SDK_OK); /* Only adds a way */
  now = wait_for(first, key, "current", "v2.bin");
  CHECK(now.own);
  CHECK(ask(first, NULL, "forget", "{'channel':'%s'}", key) == PUDN_SDK_ERR_BUSY);
  CHECK(ask(first, NULL, "forget", "{'channel':'%s','loseKey':true}", key) == PUDN_SDK_OK);
  free(secret);
  free(key);
  pudn_session_close(second);
  pudn_session_close(first);
}

static void test_wants(void) {
  seen now;
  pudn_session *owner = start("wants-owner", NULL);
  pudn_session *reader = start("wants-reader", NULL);
  char *key = open_channel(owner, "v1.bin");

  CHECK(look(owner, key, &now));
  CHECK(ask(reader, NULL, "follow", "{'link':'%s','mostBytes':1000}", now.link) == PUDN_SDK_OK);

  for (uint32_t waited = 0u; waited < WAIT_MS && now.error[0] == '\0'; waited += 50u) {
    usleep(50000);
    CHECK(look(reader, key, &now));
  }

  CHECK(strcmp(now.error, "It is larger than agreed.") == 0 && now.object[0] == '\0');
  CHECK(ask(reader, NULL, "change", "{'channel':'%s','get':false}", key) == PUDN_SDK_OK);
  usleep(600000);
  CHECK(look(reader, key, &now) && now.object[0] == '\0' && !has_file("wants-reader", "v1.bin"));
  CHECK(ask(reader, NULL, "fetch", "{'channel':'%s'}", key) == PUDN_SDK_OK);
  wait_object(reader, key, PUDN_STATE_SEEDING);
  CHECK(has_file("wants-reader", "v1.bin"));

  static const struct { const char *action; const char *request; int32_t rc; } ASKED[] = {
    { "open", "{'lifetime':5}", PUDN_SDK_ERR_ARG },
    { "open", "{'lifetime':'x'}", PUDN_SDK_ERR_ARG },
    { "open", "{'secret':'12'}", PUDN_SDK_ERR_ARG },
    { "open", "{'object':'nothing'}", PUDN_SDK_ERR_NOT_FOUND },
    { "open", "{'path':'^/v1.bin','object':'x'}", PUDN_SDK_ERR_ARG },
    { "open", "[]", PUDN_SDK_ERR_ARG },
    { "open", "", PUDN_SDK_ERR_ARG },
    { "nothing", "{}", PUDN_SDK_ERR_ARG },
    { "publish", "{}", PUDN_SDK_ERR_NOT_FOUND },
    { "end", "{'channel':'x'}", PUDN_SDK_ERR_NOT_FOUND },
    { "forget", "{}", PUDN_SDK_ERR_NOT_FOUND },
    { "follow", "{}", PUDN_SDK_ERR_ARG },
    { "follow", "{'link':'pudn://channel/v1/12'}", PUDN_SDK_ERR_ARG }
  };

  for (size_t i = 0u; i < sizeof(ASKED) / sizeof(ASKED[0]); ++i) {
    CHECK(ask(owner, NULL, ASKED[i].action, "%s", ASKED[i].request) == ASKED[i].rc);
  }

  /* Only the owner speaks */
  static const char *const OWNERS[] = { "publish", "withdraw", "end", "secret" };

  for (size_t i = 0u; i < sizeof(OWNERS) / sizeof(OWNERS[0]); ++i) {
    CHECK(ask(reader, NULL, OWNERS[i], "{'channel':'%s','path':'^/v2.bin'}", key) == PUDN_SDK_ERR_ARG);
  }

  CHECK(ask(owner, NULL, "publish", "{'channel':'%s'}", key) == PUDN_SDK_ERR_ARG);
  CHECK(ask(reader, NULL, "change", "{'channel':'%s','mostBytes':'x'}", key) == PUDN_SDK_ERR_ARG);
  CHECK(ask(reader, NULL, "change", "{'channel':'%s','downloadDir':'here'}", key) == PUDN_SDK_ERR_ARG);
  free(key);
  pudn_session_close(reader);
  pudn_session_close(owner);
}

int main(int argc, char **argv) {
  CHECK(argc == 2);
  snprintf(g_root, sizeof(g_root), "%s", argv[1]);
  write_file("v1.bin", 300000u, 1u);
  write_file("v2.bin", 400000u, 2u);
  test_words();
  test_rules();
  test_order();
  test_judging();
  test_withdrawn_at_once();
  test_newer_link();
  test_life();
  test_owner_away();
  test_kept_key();
  test_wants();
  printf("channel_test: %d checks passed\n", g_checks);

  return 0;
}
