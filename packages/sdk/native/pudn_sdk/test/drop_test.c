/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Sends between whole sessions over loopback, as people would: both ways, to
 * one and to many, with somebody away, and with somebody saying no.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "drop.h"

#define WAIT_MS 60000u

static char g_root[512];
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { \
  fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

static char *at(const char *leaf) {
  char *path = sdk_join(g_root, leaf);

  CHECK(path != NULL);

  return path;
}

static void write_file(const char *leaf, size_t len, unsigned seed) {
  char *path = at(leaf);
  FILE *fp = fopen(path, "wb");

  CHECK(fp != NULL);

  for (size_t i = 0u; i < len; ++i) {
    seed = seed * 1664525u + 1013904223u;
    fputc((int)(seed >> 24), fp);
  }

  CHECK(fclose(fp) == 0);
  free(path);
}

static int same_file(const char *a, const char *b) {
  FILE *fa = fopen(a, "rb");
  FILE *fb = fopen(b, "rb");
  int same = fa != NULL && fb != NULL;

  for (int c = 0; same && c != EOF;) {
    c = fgetc(fa);
    same = c == fgetc(fb);
  }

  if (fa != NULL) { fclose(fa); }

  if (fb != NULL) { fclose(fb); }

  return same;
}

static pudn_session *start(const char *name, const char *relay) {
  char leaf[64];
  pudn_session *s = NULL;

  snprintf(leaf, sizeof(leaf), "%s-state", name);

  char *state = at(leaf);

  snprintf(leaf, sizeof(leaf), "%s-downloads", name);

  char *downloads = at(leaf);
  pudn_session_options options = { state, downloads, 0u, 0u, 1, 1, NULL, relay, 0u, 0u, NULL };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);
  free(state);
  free(downloads);

  return s;
}

static void expect_got(const char *name, const char *leaf) {
  char got[128];

  snprintf(got, sizeof(got), "%s-downloads/%s", name, leaf);

  char *a = at(got);
  char *b = at(leaf);

  CHECK(same_file(a, b));
  free(a);
  free(b);
}

/* One request, with ' for the quotes of JSON and % for the folder of the test */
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

  int32_t rc = pudn_session_drop(s, action, request.data, out != NULL ? out : &ignored);

  free(ignored);
  pudn_buf_free(&request);

  return rc;
}

/* A text of the first drop in an answer or in the list */
static char *member(const char *json, const char *key) {
  pudn_json_doc *doc = pudn_json_parse(json, strlen(json));

  CHECK(doc != NULL);

  const char *value = pudn_json_str(doc, pudn_json_root(doc), key);
  char *copy = value != NULL ? sdk_strdup(value) : NULL;

  pudn_json_free(doc);

  return copy;
}

typedef struct {
  char state[16];
  char drop_state[16];
  char id[PUDN_SDK_ID_BYTES];
  char check[8];
  char name[DROP_NAME_BYTES];
  char note[256];
  char object[PUDN_SDK_ID_BYTES];
  uint64_t bytes;
  uint32_t items;
} seen_guest;

static void copy_member(char *out, size_t cap, const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  const char *value = pudn_json_str(doc, node, key);

  snprintf(out, cap, "%s", value != NULL ? value : "");
}

/* The newest guest in a state, of the drop with this id or of any */
static int find_guest(pudn_session *s, const char *drop, const char *state, seen_guest *out) {
  char *text = NULL;
  int found = 0;

  CHECK(pudn_session_drops_json(s, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  CHECK(doc != NULL);

  const pudn_json_node *drops = pudn_json_get(doc, pudn_json_root(doc), "drops");

  for (const pudn_json_node *d = pudn_json_first(doc, drops); d != NULL && !found; d = pudn_json_next(doc, d)) {
    if (drop != NULL && strcmp(pudn_json_str(doc, d, "id"), drop) != 0) {
      continue;
    }

    for (const pudn_json_node *g = pudn_json_first(doc, pudn_json_get(doc, d, "guests")); g != NULL && !found; g = pudn_json_next(doc, g)) {
      if (strcmp(pudn_json_str(doc, g, "state"), state) != 0) {
        continue;
      }

      const pudn_json_node *items = pudn_json_get(doc, g, "items");
      const pudn_json_node *first = pudn_json_first(doc, items);

      found = 1;
      memset(out, 0, sizeof(*out));
      copy_member(out->state, sizeof(out->state), doc, g, "state");
      copy_member(out->drop_state, sizeof(out->drop_state), doc, d, "state");
      copy_member(out->id, sizeof(out->id), doc, g, "id");
      copy_member(out->check, sizeof(out->check), doc, g, "check");
      copy_member(out->name, sizeof(out->name), doc, g, "name");
      copy_member(out->note, sizeof(out->note), doc, g, "note");
      out->items = items->count;

      if (first != NULL) {
        copy_member(out->object, sizeof(out->object), doc, first, "object");
        (void)pudn_json_u64(doc, first, "bytes", &out->bytes);
      }
    }
  }

  pudn_json_free(doc);
  free(text);

  return found;
}

/* Until something of this size arrived, or was seen to arrive */
static void wait_delivered(pudn_session *s, uint64_t bytes) {
  uint64_t until = sdk_now_ms() + WAIT_MS;
  char wanted[64];

  snprintf(wanted, sizeof(wanted), "\"movedBytes\":%llu", (unsigned long long)bytes);

  for (int found = 0; !found;) {
    char *text = NULL;

    CHECK(sdk_now_ms() <= until);
    CHECK(pudn_session_drops_json(s, &text) == PUDN_SDK_OK);

    for (const char *p = text; (p = strstr(p, "\"state\":\"delivered\"")) != NULL && !found; ++p) {
      const char *end = strstr(p, "\"items\"");
      const char *at_bytes = strstr(p, wanted);

      found = at_bytes != NULL && at_bytes < end;
    }

    free(text);
    usleep(20000);
  }
}

static seen_guest wait_guest(pudn_session *s, const char *drop, const char *state) {
  seen_guest g;
  uint64_t until = sdk_now_ms() + WAIT_MS;

  while (!find_guest(s, drop, state, &g)) {
    if (sdk_now_ms() > until) {
      char *text = NULL;

      (void)pudn_session_drops_json(s, &text);
      fprintf(stderr, "no guest is %s: %s\n", state, text);
    }

    CHECK(sdk_now_ms() <= until);
    usleep(20000);
  }

  return g;
}

static int count_in(pudn_session *s, const char *key) {
  char *text = NULL;

  CHECK(pudn_session_drops_json(s, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));
  int count = (int)pudn_json_get(doc, pudn_json_root(doc), key)->count;

  pudn_json_free(doc);
  free(text);

  return count;
}

static void contact_of(pudn_session *s, uint32_t index, char id[PUDN_SDK_ID_BYTES]) {
  char *text = NULL;

  CHECK(pudn_session_drops_json(s, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));
  const pudn_json_node *c = pudn_json_first(doc, pudn_json_get(doc, pudn_json_root(doc), "contacts"));

  while (index-- > 0u && c != NULL) {
    c = pudn_json_next(doc, c);
  }

  CHECK(c != NULL);
  snprintf(id, PUDN_SDK_ID_BYTES, "%s", pudn_json_str(doc, c, "id"));
  pudn_json_free(doc);
  free(text);
}

static uint32_t objects_of(pudn_session *s) {
  uint32_t count = 0u;

  CHECK(pudn_session_list(s, NULL, 0u, &count) == PUDN_SDK_OK);

  return count;
}

static void test_codes(void) {
  char code[SDK_CODE_BYTES];
  char shown[SDK_CODE_BYTES + 8u];
  char root[65];
  char again[65];
  sdk_invite invite;

  for (int longer = 0; longer < 2; ++longer) {
    CHECK(sdk_invite_make(longer, code) == PUDN_SDK_OK);
    CHECK(strlen(code) == (longer ? SDK_CODE_LONG : SDK_CODE_SHORT));
    sdk_invite_show(code, shown);
    CHECK(sdk_invite_read(shown, &invite) == PUDN_SDK_OK && strcmp(invite.code, code) == 0);

    for (size_t i = 0u; code[i] != '\0'; ++i) { /* Any one wrong symbol is noticed at once */
      char wrong[SDK_CODE_BYTES];

      memcpy(wrong, code, sizeof(wrong));
      wrong[i] = wrong[i] == '7' ? '8' : '7';
      CHECK(sdk_invite_read(wrong, &invite) == PUDN_SDK_ERR_ARG);
    }
  }

  /* As people write it. The check symbol of 01000000000 is 3. */
  CHECK(sdk_invite_read(" oloo-oooo-ooo3 ", &invite) == PUDN_SDK_OK && strcmp(invite.code, "010000000003") == 0);
  CHECK(sdk_invite_read("https://example.org/get#drop/v1/010000000003?name=A%20b&relay=10.0.0.1:5&peer=bad&x=1", &invite) == PUDN_SDK_OK);
  CHECK(strcmp(invite.hints.name, "A b") == 0 && invite.hints.relay_count == 1u && invite.hints.peer_count == 0u);
  CHECK(sdk_invite_read("", &invite) != PUDN_SDK_OK && sdk_invite_read("0100", &invite) != PUDN_SDK_OK);
  CHECK(sdk_invite_root("010000000003", root) == PUDN_SDK_OK && sdk_invite_root("010000000003", again) == PUDN_SDK_OK);
  CHECK(strcmp(root, again) == 0);
  printf("codes [OK]\n");
}

static void test_clean(void) {
  char out[16];

  sdk_text_clean(out, sizeof(out), "a\x1b[2Jb\xE2\x80\xAE" "c\nd", 0);
  CHECK(strcmp(out, "a[2Jbcd") == 0);
  sdk_text_clean(out, sizeof(out), "a\nb", 1);
  CHECK(strcmp(out, "a\nb") == 0);
  sdk_text_clean(out, sizeof(out), "\xC3", 0);
  CHECK(out[0] == '\0');
  sdk_text_clean(out, 4u, "ab\xC3\xA9", 0); /* Never cut in the middle of a letter */
  CHECK(strcmp(out, "ab") == 0);
  printf("text of others [OK]\n");
}

/* A gives with a link; B looks at the offer, agrees, and has the file */
static void test_give(void) {
  pudn_session *a = start("give-a", NULL);
  pudn_session *b = start("give-b", NULL);
  char *told = NULL;
  char *called = NULL;

  CHECK(ask(a, NULL, "name", "{'name':'Ana'}") == PUDN_SDK_OK);
  CHECK(ask(a, &told, "open", "{'paths':['^/one.bin','^/two.bin']}") == PUDN_SDK_OK);

  char *link = member(told, "link");
  char *drop = member(told, "id");

  CHECK(link != NULL && strstr(link, "pudn://drop/v1/") == link);
  CHECK(ask(b, &called, "call", "{'to':'%s'}", link) == PUDN_SDK_OK);

  seen_guest asking = wait_guest(b, NULL, "asking");
  seen_guest waiting = wait_guest(a, drop, "waiting");

  CHECK(asking.items == 2u && asking.bytes == 300000u && strcmp(asking.name, "Ana") == 0);
  CHECK(strlen(asking.check) == 6u && strcmp(asking.check, waiting.check) == 0);
  CHECK(objects_of(b) == 0u); /* Nothing moves before the yes */
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true}", asking.id) == PUDN_SDK_OK);
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true}", asking.id) == PUDN_SDK_ERR_NOT_FOUND);

  seen_guest done = wait_guest(a, drop, "delivered");

  CHECK(strcmp(done.drop_state, "done") == 0);
  (void)wait_guest(b, NULL, "delivered");
  expect_got("give-b", "one.bin");
  expect_got("give-b", "two.bin");
  CHECK(count_in(a, "contacts") == 0);
  free(called);
  called = NULL;

  /* The code was good for one */
  pudn_session *c = start("give-c", NULL);

  CHECK(ask(c, NULL, "call", "{'to':'%s','lifetime':3}", link) == PUDN_SDK_OK);
  usleep(1500000);
  CHECK(objects_of(c) == 0u);
  pudn_session_close(c);
  free(told);
  free(link);
  free(drop);
  pudn_session_close(a);
  pudn_session_close(b);
  printf("a to b [OK]\n");
}

/* B waits to be given something, and A comes with it. Then the same with a no. */
static void test_take(void) {
  pudn_session *a = start("take-a", NULL);
  pudn_session *b = start("take-b", NULL);
  char *told = NULL;

  CHECK(ask(b, &told, "open", "{'way':'take'}") == PUDN_SDK_OK);

  char *link = member(told, "link");

  CHECK(ask(a, NULL, "call", "{'to':'%s','paths':['^/one.bin'],'note':'For you'}", link) == PUDN_SDK_OK);

  seen_guest g = wait_guest(b, NULL, "asking");

  CHECK(strcmp(g.note, "For you") == 0 && g.items == 1u);
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':false}", g.id) == PUDN_SDK_OK);

  seen_guest no = wait_guest(a, NULL, "declined");

  CHECK(strcmp(no.drop_state, "declined") == 0);
  CHECK(objects_of(b) == 0u);

  /* A no does not use the place up, so the next one may come */
  CHECK(ask(a, NULL, "call", "{'to':'%s','paths':['^/two.bin']}", link) == PUDN_SDK_OK);
  g = wait_guest(b, NULL, "asking");
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true,'downloadDir':'^/elsewhere'}", g.id) == PUDN_SDK_OK);
  (void)wait_guest(a, NULL, "delivered");

  char *got = at("elsewhere/two.bin");
  char *want = at("two.bin");

  CHECK(same_file(got, want));
  free(got);
  free(want);
  free(told);
  free(link);

  /* Only words, and nothing to download */
  told = NULL;
  CHECK(ask(a, &told, "open", "{'note':'Just a word'}") == PUDN_SDK_OK);
  link = member(told, "link");
  CHECK(ask(b, NULL, "call", "{'to':'%s'}", link) == PUDN_SDK_OK);
  g = wait_guest(b, NULL, "asking");
  CHECK(g.items == 0u && strcmp(g.note, "Just a word") == 0);
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true}", g.id) == PUDN_SDK_OK);

  char *id = member(told, "id");

  (void)wait_guest(a, id, "delivered");
  free(id);
  free(told);
  free(link);

  /* Both take, so there is nothing to do, and both are told */
  told = NULL;
  CHECK(ask(b, &told, "open", "{'way':'take'}") == PUDN_SDK_OK);
  link = member(told, "link");

  char *called = NULL;

  CHECK(ask(a, &called, "call", "{'to':'%s'}", link) == PUDN_SDK_OK);
  id = member(called, "id");
  g = wait_guest(a, id, "failed");
  CHECK(strcmp(g.drop_state, "failed") == 0);
  free(id);
  free(called);
  free(told);
  free(link);
  CHECK(ask(a, NULL, "open", "{'way':'give'}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(a, NULL, "open", "{'objects':['0123456789abcdef']}") == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(ask(a, NULL, "call", "{'to':'nonsense'}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(a, NULL, "dance", "{}") == PUDN_SDK_ERR_ARG);
  pudn_session_close(a);
  pudn_session_close(b);
  printf("b to a, a no, and words only [OK]\n");
}

static void befriend(pudn_session *a, pudn_session *b) {
  char *told = NULL;
  int before = count_in(a, "contacts");

  CHECK(ask(a, &told, "open", "{'note':'Hello','remember':true}") == PUDN_SDK_OK);

  char *link = member(told, "link");
  char *drop = member(told, "id");
  char *called = NULL;

  CHECK(ask(b, &called, "call", "{'to':'%s'}", link) == PUDN_SDK_OK);

  char *id = member(called, "id");
  seen_guest g = wait_guest(b, id, "asking");

  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true,'remember':true}", g.id) == PUDN_SDK_OK);
  (void)wait_guest(a, drop, "delivered");
  CHECK(count_in(a, "contacts") == before + 1 && count_in(b, "contacts") > 0);
  free(id);
  free(called);
  free(told);
  free(link);
  free(drop);
}

/*
 * People who met once need no code again, in either direction, to one or to
 * several, and also when somebody is away. All of it through a relay, as if
 * they were far apart.
 */
static void test_contacts(void) {
  pudn_relay *relay = NULL;
  char meet[64];
  char to_b[PUDN_SDK_ID_BYTES], to_c[PUDN_SDK_ID_BYTES], to_a[PUDN_SDK_ID_BYTES];
  char *told = NULL;

  CHECK(pudn_relay_open(0u, PUDN_REACH_QUIET, NULL, &relay) == PUDN_SDK_OK);
  snprintf(meet, sizeof(meet), "127.0.0.1:%u", (unsigned)pudn_relay_port(relay));

  pudn_session *a = start("far-a", meet);
  pudn_session *b = start("far-b", NULL); /* Knows no relay, and learns of this one from the link */
  pudn_session *c = start("far-c", meet);

  CHECK(ask(b, NULL, "name", "{'name':'Ben'}") == PUDN_SDK_OK);
  befriend(a, b);
  contact_of(a, 0u, to_b);
  befriend(a, c);
  contact_of(a, 0u, to_c); /* The newest is first */
  contact_of(b, 0u, to_a);
  CHECK(strcmp(to_b, to_c) != 0);

  /* B to A, and A decides */
  CHECK(ask(b, NULL, "send", "{'contacts':['%s'],'paths':['^/one.bin']}", to_a) == PUDN_SDK_OK);

  seen_guest g = wait_guest(a, NULL, "asking");

  CHECK(strcmp(g.name, "Ben") == 0);
  CHECK(ask(a, NULL, "answer", "{'guest':'%s','accept':true}", g.id) == PUDN_SDK_OK);
  wait_delivered(a, 300000u);
  expect_got("far-a", "one.bin");

  /* A to both, while B is away. C trusts A and is not asked. */
  char a_at_c[PUDN_SDK_ID_BYTES];

  contact_of(c, 0u, a_at_c);
  CHECK(ask(c, NULL, "contact", "{'contact':'%s','trusted':true,'name':'My laptop'}", a_at_c) == PUDN_SDK_OK);
  CHECK(ask(b, NULL, "contact", "{'contact':'%s','trusted':true}", to_a) == PUDN_SDK_OK);
  pudn_session_close(b);
  CHECK(ask(a, &told, "send", "{'contacts':['%s','%s'],'paths':['^/two.bin']}", to_b, to_c) == PUDN_SDK_OK);
  free(told);
  wait_delivered(c, 200000u);
  expect_got("far-c", "two.bin");

  /* A restarts too, and still has to deliver to B */
  pudn_session_close(a);
  a = start("far-a", meet);
  CHECK(count_in(a, "contacts") == 2 && count_in(a, "drops") == 1);
  b = start("far-b", NULL);
  wait_delivered(b, 200000u);
  expect_got("far-b", "two.bin");
  wait_delivered(a, 200000u);

  /* Whoever is forgotten cannot come again */
  CHECK(ask(a, NULL, "forget", "{'contact':'%s'}", to_b) == PUDN_SDK_OK);
  CHECK(ask(a, NULL, "forget", "{'contact':'%s'}", to_b) == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(ask(a, NULL, "send", "{'contacts':['%s'],'note':'x'}", to_b) == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(ask(b, NULL, "send", "{'contacts':['%s'],'note':'x','lifetime':2}", to_a) == PUDN_SDK_OK);
  usleep(3000000);
  CHECK(!find_guest(a, NULL, "asking", &g));
  pudn_session_close(a);
  pudn_session_close(b);
  pudn_session_close(c);
  pudn_relay_close(relay);
  printf("contacts far away, a group, somebody absent [OK]\n");
}

/* Many give to one, who agreed beforehand to anything small enough */
static void test_box(void) {
  static const char *const GIVERS[] = { "box-1", "box-2", "box-3" };
  pudn_session *givers[3];
  pudn_session *box = start("box", NULL);
  char *told = NULL;

  CHECK(ask(box, &told, "open", "{'way':'take','takeAll':true,'mostBytes':-1}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(box, &told, "open", "{'way':'take','takeAll':true,'mostBytes':'1000'}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(box, &told, "open", "{'way':'take','takeAll':true,'mostBytes':null}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(box, &told, "open", "{'way':'take','uses':0,'lifetime':0,'takeAll':true,'mostBytes':250000}") == PUDN_SDK_OK);

  char *link = member(told, "link");
  char *code = member(told, "code");
  char *drop = member(told, "id");

  CHECK(strlen(code) > 26u);

  for (size_t i = 0u; i < 3u; ++i) {
    char leaf[16];

    snprintf(leaf, sizeof(leaf), "gift%zu.bin", i);
    write_file(leaf, 50000u + 1000u * i, 77u + (unsigned)i);
    givers[i] = start(GIVERS[i], NULL);
    CHECK(ask(givers[i], NULL, "call", "{'to':'%s','paths':['^/%s']}", link, leaf) == PUDN_SDK_OK);
  }

  for (size_t i = 0u; i < 3u; ++i) {
    char leaf[16];

    snprintf(leaf, sizeof(leaf), "gift%zu.bin", i);
    (void)wait_guest(givers[i], NULL, "delivered");
    expect_got("box", leaf);
  }

  /* Larger than what was agreed to, so somebody has to look */
  CHECK(ask(givers[0], NULL, "call", "{'to':'%s','paths':['^/one.bin']}", link) == PUDN_SDK_OK);

  seen_guest g = wait_guest(box, drop, "asking");

  CHECK(g.bytes == 300000u);

  /* Closing the box ends the talk that is going on */
  CHECK(ask(box, NULL, "close", "{'drop':'%s'}", drop) == PUDN_SDK_OK);
  CHECK(ask(box, NULL, "close", "{'drop':'%s'}", drop) == PUDN_SDK_ERR_NOT_FOUND);
  (void)wait_guest(givers[0], NULL, "failed");
  CHECK(!find_guest(box, NULL, "asking", &g));

  for (size_t i = 0u; i < 3u; ++i) {
    pudn_session_close(givers[i]);
  }

  pudn_session_close(box);
  free(told);
  free(link);
  free(code);
  free(drop);
  printf("many to one [OK]\n");
}

/* The giver looks at who came before anything is shown, and a restart changes nothing */
static void test_confirm(void) {
  pudn_session *a = start("careful-a", NULL);
  pudn_session *b = start("careful-b", NULL);
  char *told = NULL;

  CHECK(ask(a, &told, "open", "{'paths':['^/one.bin'],'confirm':true}") == PUDN_SDK_OK);

  char *link = member(told, "link");
  char *code = member(told, "code");

  pudn_session_close(a);
  a = start("careful-a", NULL);
  free(told);
  CHECK(pudn_session_drops_json(a, &told) == PUDN_SDK_OK && strstr(told, code) != NULL);

  char port[32];

  snprintf(port, sizeof(port), "127.0.0.1:%u", (unsigned)pudn_session_peer_port(a));
  CHECK(ask(b, NULL, "call", "{'to':'pudn://drop/v1/%s?peer=%s'}", code, port) == PUDN_SDK_OK);

  seen_guest g = wait_guest(a, NULL, "asking");
  seen_guest other;

  CHECK(!find_guest(b, NULL, "asking", &other));
  CHECK(ask(a, NULL, "answer", "{'guest':'%s','accept':true}", g.id) == PUDN_SDK_OK);
  other = wait_guest(b, NULL, "asking");
  CHECK(strcmp(other.check, g.check) == 0);
  CHECK(ask(b, NULL, "answer", "{'guest':'%s','accept':true}", other.id) == PUDN_SDK_OK);
  (void)wait_guest(a, NULL, "delivered");
  expect_got("careful-b", "one.bin");
  free(told);
  free(link);
  free(code);
  pudn_session_close(a);
  pudn_session_close(b);
  printf("a giver who looks first [OK]\n");
}

/* A place gives away nothing to those who treat it as an object, and an object is no place */
static void test_walls(void) {
  pudn_session *a = start("walls-a", NULL);
  char *told = NULL;
  char root[65];
  char id[PUDN_SDK_ID_BYTES];
  uint8_t piece[256];
  uint8_t kind = 0u;
  size_t len = 0u;
  pudn_secure_conn conn;
  char *path = at("one.bin");

  CHECK(pudn_session_add_path(a, path, NULL, id) == PUDN_SDK_OK);
  free(path);
  CHECK(ask(a, &told, "open", "{'objects':['%s']}", id) == PUDN_SDK_OK);

  char *link = member(told, "link");
  sdk_invite invite;

  CHECK(sdk_invite_read(link, &invite) == PUDN_SDK_OK && sdk_invite_root(invite.code, root) == PUDN_SDK_OK);

  int fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, pudn_session_peer_port(a), 2000);

  CHECK(fd >= 0 && pudn_secure_handshake_client(fd, SDK_CAPS, root, &conn) == PUDN_PLAYER_OK);
  CHECK(pudn_secure_send_frame(&conn, PUDN_WIRE_DESC, (const uint8_t *)root, 64u) == PUDN_PLAYER_OK);
  CHECK(pudn_secure_recv_frame(&conn, &kind, piece, sizeof(piece), &len) == PUDN_PLAYER_OK && kind == PUDN_WIRE_DESC && len == 0u);
  close(fd);

  /* With the link of the object itself */
  sdk_object *o = sdk_object_find(a, id);

  while (!sdk_object_is_offered(o)) {
    usleep(20000);
  }

  memcpy(root, o->link.root_hex, sizeof(root));
  sdk_object_release(o);
  fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, pudn_session_peer_port(a), 2000);
  CHECK(fd >= 0 && pudn_secure_handshake_client(fd, SDK_CAPS, root, &conn) == PUDN_PLAYER_OK);

  static const char HELLO[] = "\0{\"say\":\"hello\",\"way\":\"take\",\"commit\":\"0000000000000000000000000000000000000000000000000000000000000000\"}";

  CHECK(pudn_secure_send_frame(&conn, PUDN_WIRE_DROP, (const uint8_t *)HELLO, sizeof(HELLO) - 1u) == PUDN_PLAYER_OK);
  CHECK(pudn_secure_recv_frame(&conn, &kind, piece, sizeof(piece) - 1u, &len) == PUDN_PLAYER_OK);
  piece[len] = '\0';
  CHECK(kind == PUDN_WIRE_DROP && strstr((const char *)piece + 1, "refused") != NULL);
  close(fd);
  free(told);
  free(link);
  pudn_session_close(a);
  printf("places and objects apart [OK]\n");
}

static int32_t wait_settled(pudn_session *s, const char *id) {
  pudn_object_info info;
  uint64_t until = sdk_now_ms() + WAIT_MS;

  do {
    usleep(20000);
    CHECK(pudn_session_info(s, id, &info) == PUDN_SDK_OK && sdk_now_ms() < until);
  } while (info.state != PUDN_STATE_SEEDING && info.state != PUDN_STATE_ERROR);

  return info.state;
}

/* A yes is for what was shown, and for nothing else */
static void test_terms(void) {
  pudn_session *a = start("terms-a", NULL);
  pudn_session *b = start("terms-b", NULL);
  char id[PUDN_SDK_ID_BYTES], taken[PUDN_SDK_ID_BYTES];
  char terms[65], other[65];
  char *text = NULL;
  pudn_parsed_uri link;
  pudn_object_info info;
  char *path = at("one.bin");

  CHECK(pudn_session_add_path(a, path, NULL, id) == PUDN_SDK_OK && wait_settled(a, id) == PUDN_STATE_SEEDING);
  free(path);
  CHECK(pudn_session_share_link(a, id, &text) == PUDN_SDK_OK && pudn_uri_parse(text, &link) == PUDN_PLAYER_OK);
  sdk_terms("one.bin", 300000u, 1u, terms);
  struct { const char *name; uint64_t bytes; uint32_t files; } LIES[] = { { "two.bin", 300000u, 1u }, { "one.bin", 299999u, 1u }, { "one.bin", 300000u, 2u } };

  for (size_t i = 0u; i < 3u; ++i) {
    sdk_terms(LIES[i].name, LIES[i].bytes, LIES[i].files, other);
    CHECK(strcmp(other, terms) != 0);
    CHECK(sdk_session_take(b, &link, NULL, other, taken) == PUDN_SDK_OK);
    CHECK(wait_settled(b, taken) == PUDN_STATE_ERROR);
    CHECK(pudn_session_remove(b, taken, 1) == PUDN_SDK_OK);
  }

  CHECK(sdk_session_take(b, &link, NULL, terms, taken) == PUDN_SDK_OK && wait_settled(b, taken) == PUDN_STATE_SEEDING);
  CHECK(sdk_session_take(b, &link, NULL, other, taken) == PUDN_SDK_ERR_INTEGRITY); /* Also when it is here already */

  /* What its owner paused stays paused */
  CHECK(pudn_session_pause(b, taken) == PUDN_SDK_OK);
  CHECK(sdk_session_take(b, &link, NULL, terms, taken) == PUDN_SDK_OK);
  usleep(300000);
  CHECK(pudn_session_info(b, taken, &info) == PUDN_SDK_OK && info.state == PUDN_STATE_PAUSED);
  pudn_sdk_free(text);
  pudn_session_close(a);
  pudn_session_close(b);
  printf("a yes for one thing only [OK]\n");
}

/* A relay that somebody else names may not lead into our own network by its name */
static void test_told_relays(void) {
  pudn_relay *relay = NULL;
  pudn_parsed_uri ways;
  char root[65];

  CHECK(pudn_relay_open(0u, PUDN_REACH_QUIET, NULL, &relay) == PUDN_SDK_OK);

  int fd = pudn_net_connect("localhost", pudn_relay_port(relay), 1000);

  CHECK(fd >= 0);
  close(fd);
  CHECK(pudn_net_connect_public("localhost", pudn_relay_port(relay), 1000) < 0);
  CHECK(pudn_net_connect_public("127.0.0.1", pudn_relay_port(relay), 1000) < 0);

  pudn_session *s = start("told", NULL);

  CHECK(sdk_random_hex(root, 64u) == PUDN_SDK_OK);
  memset(&ways, 0, sizeof(ways));
  ways.relay_count = 1u;
  snprintf(ways.relays[0], sizeof(ways.relays[0]), "localhost:%u", (unsigned)pudn_relay_port(relay));

  sdk_object *told = sdk_place_open(s, root, PLACE_THEIRS);
  sdk_object *asked = sdk_place_open(s, root, PLACE_THEIRS);

  CHECK(told != NULL && asked != NULL);
  sdk_object_add_told(told, &ways);
  sdk_object_add_hints(asked, &ways);
  CHECK(told->peers[0].told && !asked->peers[0].told);

  /* Being met there does not make it one that we chose */
  sdk_object_lend(told, ways.relays[0], 1);
  CHECK(s->relay_count == 1u && atomic_load(&s->relay_told[0]) && !sdk_relay_is_ours(s, ways.relays[0]));
  sdk_object_lend(told, ways.relays[0], 0); /* Ours from now on */
  sdk_object_lend(told, ways.relays[0], 1);
  CHECK(!atomic_load(&s->relay_told[0]) && sdk_relay_is_ours(s, ways.relays[0]));
  sdk_place_close(asked);
  sdk_object_release(asked);
  asked = sdk_place_open(s, root, PLACE_THEIRS);
  sdk_object_add_told(asked, &ways);
  CHECK(!asked->peers[0].told);
  sdk_place_close(told);
  sdk_place_close(asked);
  sdk_object_release(told);
  sdk_object_release(asked);
  pudn_session_close(s);
  pudn_relay_close(relay);
  printf("relays that others name [OK]\n");
}

/* The device with this name in the circle a session is in; its id, or NULL when it is not there */
static char *device_named(pudn_session *s, const char *name, uint32_t *count) {
  char *text = NULL;
  char *id = NULL;

  CHECK(pudn_session_drops_json(s, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  CHECK(doc != NULL);
  *count = 0u;

  const pudn_json_node *drops = pudn_json_get(doc, pudn_json_root(doc), "drops");

  for (const pudn_json_node *d = pudn_json_first(doc, drops); d != NULL; d = pudn_json_next(doc, d)) {
    const pudn_json_node *devices = pudn_json_get(doc, d, "devices");

    for (const pudn_json_node *n = devices != NULL ? pudn_json_first(doc, devices) : NULL; n != NULL; n = pudn_json_next(doc, n)) {
      ++*count;
      CHECK(pudn_json_get(doc, n, "address") == NULL); /* Not for screens */

      if (strcmp(pudn_json_str(doc, n, "name"), name) == 0 && id == NULL) {
        id = sdk_strdup(pudn_json_str(doc, n, "id"));
      }
    }
  }

  pudn_json_free(doc);
  free(text);

  return id;
}

/* Wait until a circle holds so many others, one of them with this name */
static char *wait_device(pudn_session *s, const char *name, uint32_t others) {
  for (uint32_t waited = 0u; waited < WAIT_MS; waited += 50u) {
    uint32_t count = 0u;
    char *id = device_named(s, name, &count);

    if (id != NULL && count == others) {
      return id;
    }

    free(id);
    usleep(50000u);
  }

  CHECK(!"the device never came");

  return NULL;
}

static void wait_devices(pudn_session *s, uint32_t others) {
  uint32_t count = others + 1u;

  for (uint32_t waited = 0u; count != others && waited < WAIT_MS; waited += 50u) {
    free(device_named(s, "", &count));
    usleep(50000u);
  }

  CHECK(count == others);
}

static void test_circle(void) {
  char *told = NULL;

  write_file("across.bin", 300000u, 61u);

  pudn_session *desk = start("circle-desk", NULL);
  pudn_session *lap = start("circle-lap", NULL);
  pudn_session *hand = start("circle-hand", NULL);

  CHECK(ask(desk, NULL, "name", "{'name':'Desk'}") == PUDN_SDK_OK);
  CHECK(ask(lap, NULL, "name", "{'name':'Lap','device':'laptop'}") == PUDN_SDK_OK);
  CHECK(ask(hand, NULL, "name", "{'name':'Hand','device':'phone'}") == PUDN_SDK_OK);
  CHECK(ask(desk, NULL, "open", "{'way':'meet','note':'x'}") == PUDN_SDK_ERR_ARG);
  CHECK(ask(desk, &told, "open", "{'way':'meet'}") == PUDN_SDK_OK);

  char *link = member(told, "link");
  char *circle = member(told, "id");

  CHECK(strstr(link, "circle=1") != NULL);
  free(told);

  CHECK(ask(lap, &told, "call", "{'to':'%s'}", link) == PUDN_SDK_OK);

  char *lap_circle = member(told, "id");
  char *way = member(told, "way");

  CHECK(strcmp(way, "meet") == 0);
  free(way);
  free(told);
  CHECK(ask(hand, NULL, "call", "{'to':'%s','way':'meet'}", link) == PUDN_SDK_OK);
  free(wait_device(desk, "Lap", 2u));
  free(wait_device(hand, "Desk", 2u));
  free(wait_device(lap, "Desk", 2u));

  /* From one member to another, and the one who keeps the circle holds nothing of it */
  char *target = wait_device(hand, "Lap", 2u);

  CHECK(ask(hand, NULL, "call", "{'device':'%s'}", target) == PUDN_SDK_ERR_ARG);
  CHECK(ask(hand, NULL, "call", "{'device':'0123456789abcdef','note':'x'}") == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(ask(hand, &told, "call", "{'device':'%s','paths':['^/across.bin'],'note':'Look'}", target) == PUDN_SDK_OK);

  char *sent = member(told, "id");

  CHECK(strstr(told, "\"code\"") == NULL);
  free(told);

  seen_guest g = wait_guest(lap, NULL, "asking");

  CHECK(strcmp(g.name, "Hand") == 0 && strcmp(g.note, "Look") == 0);
  CHECK(ask(lap, NULL, "answer", "{'guest':'%s','accept':true}", g.id) == PUDN_SDK_OK);
  g = wait_guest(hand, sent, "delivered");
  CHECK(g.bytes == 300000u);
  expect_got("circle-lap", "across.bin");
  CHECK(objects_of(desk) == 0u);
  free(sent);
  free(target);

  /* Somebody who restarts is back by itself, and one who closes the circle is gone */
  pudn_session_close(hand);
  wait_devices(desk, 1u);
  hand = start("circle-hand", NULL);
  free(wait_device(lap, "Hand", 2u));
  /* The keeper removes one device: the other stays, and the old link admits nobody */
  char *hand_id = wait_device(desk, "Hand", 2u);
  char *old_link = sdk_strdup(link);

  CHECK(ask(lap, NULL, "remove", "{'drop':'%s','device':'%s'}", lap_circle, hand_id) == PUDN_SDK_ERR_ARG);
  CHECK(ask(desk, &told, "remove", "{'drop':'%s','device':'%s'}", circle, hand_id) == PUDN_SDK_OK);

  char *fresh = member(told, "link");

  CHECK(fresh != NULL && strcmp(fresh, old_link) != 0);
  free(told);
  free(hand_id);
  wait_devices(desk, 1u);
  free(wait_device(lap, "Desk", 1u));

  uint32_t seen = 0u;

  CHECK(device_named(desk, "Hand", &seen) == NULL);
  CHECK(ask(hand, NULL, "call", "{'to':'%s','way':'meet'}", old_link) == PUDN_SDK_OK);
  usleep(400000u);
  CHECK(device_named(desk, "Hand", &seen) == NULL);
  free(old_link);
  free(fresh);

  CHECK(ask(lap, NULL, "close", "{'drop':'%s'}", lap_circle) == PUDN_SDK_OK);
  wait_devices(desk, 0u);
  wait_devices(lap, 0u);

  /* The end of the circle is the end for everybody */
  CHECK(ask(desk, NULL, "close", "{'drop':'%s'}", circle) == PUDN_SDK_OK);
  wait_devices(hand, 0u);
  free(link);
  free(circle);
  free(lap_circle);
  pudn_session_close(desk);
  pudn_session_close(lap);
  pudn_session_close(hand);
  printf("a circle of devices [OK]\n");
}

/* A circle that ends without being closed leaves no address behind at which it could be called */
static void test_no_circle(void) {
  char *told = NULL;
  int ended = 0;
  uint32_t live = 0u;
  pudn_session *desk = start("circle-box", NULL);
  pudn_session *lap = start("circle-lost", NULL);

  CHECK(ask(desk, &told, "open", "{'way':'take'}") == PUDN_SDK_OK);

  char *link = member(told, "link");

  free(told);
  CHECK(ask(lap, NULL, "call", "{'to':'%s','way':'meet'}", link) == PUDN_SDK_OK);

  for (int i = 0; i < 400 && !ended; ++i) {
    pthread_mutex_lock(&lap->drops->lock);
    live = 0u;

    for (const sdk_drop *d = lap->drops->list; d != NULL; d = d->next) {
      ended = ended || (d->circle != NULL && d->state == DROP_FAILED);
      live += drop_is_live(d) != 0;
    }

    pthread_mutex_unlock(&lap->drops->lock);
    usleep(ended ? 0u : 50000u);
  }

  CHECK(ended);
  CHECK(live == 0u);
  free(link);
  pudn_session_close(desk);
  pudn_session_close(lap);
  printf("a circle that is none leaves nothing open [OK]\n");
}

static void test_devices(void) {
  sdk_circle *c = (sdk_circle *)calloc(1u, sizeof(*c));
  sdk_invite address;
  sdk_device device;

  CHECK(c != NULL);
  memset(&address, 0, sizeof(address));

  for (uint32_t i = 0u; i < CIRCLE_MOST_DEVICES; ++i) {
    CHECK(sdk_invite_make(1, address.code) == PUDN_SDK_OK);
    CHECK(circle_make("A\nname\x1b[2J", "rocket", &address, &device));
    CHECK(strcmp(device.kind, "device") == 0 && strchr(device.name, '\n') == NULL && strchr(device.name, '\x1b') == NULL);
    CHECK(circle_add(c, &device) == (i < CIRCLE_MOST_DEVICES - 1u));
  }

  uint32_t version = c->version;

  device = c->devices[3];
  CHECK(circle_add(c, &device) && c->version == version && c->count == CIRCLE_MOST_DEVICES - 1u);
  circle_remove(c, device.id);
  CHECK(c->count == CIRCLE_MOST_DEVICES - 2u && circle_find(c, device.id) == NULL && c->version != version);
  circle_remove(c, device.id);
  CHECK(c->count == CIRCLE_MOST_DEVICES - 2u);

  /* A name that several have is shown with a mark of each, and one that nobody shares without */
  char mark[CIRCLE_MARK_BYTES];
  char other[CIRCLE_MARK_BYTES];
  sdk_device self = device;

  circle_mark(c, &self, &c->devices[0], mark);
  circle_mark(c, &self, &self, other);
  CHECK(strlen(mark) == 4u && strncasecmp(mark, c->devices[0].id, 4u) == 0);
  CHECK(strlen(other) == 4u && strncasecmp(other, self.id, 4u) == 0);
  c->count = 1u;
  snprintf(self.name, sizeof(self.name), "B");
  circle_mark(c, &self, &c->devices[0], mark);
  circle_mark(c, &self, &self, other);
  CHECK(mark[0] == '\0' && other[0] == '\0');
  circle_replace(c, &self, 1u, 2u);
  CHECK(c->count == 1u && c->unreachable == 2u);
  free(c);
  printf("a list of devices [OK]\n");
}

int main(int argc, char **argv) {
  CHECK(argc == 2);
  snprintf(g_root, sizeof(g_root), "%s", argv[1]);
  write_file("one.bin", 300000u, 1u);
  write_file("two.bin", 200000u, 2u);
  test_codes();
  test_clean();
  test_terms();
  test_devices();
  test_circle();
  test_no_circle();
  test_told_relays();
  test_give();
  test_take();
  test_confirm();
  test_walls();
  test_box();
  test_contacts();
  printf("%d checks passed\n", g_checks);

  return 0;
}
