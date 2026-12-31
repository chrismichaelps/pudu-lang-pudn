/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What a person decides about downloads: their turns, speeds, files, places and
 * for how long they are shared.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"

#define WAIT_MS 60000u
#define BLOCK_BYTES 65536u
#define FILES 3u
#define NOBODY "pudn://v1/pudn:obj:v1:sha256-v1:%064x?root=%064x"

static char g_root[512];
static _Atomic int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { \
  fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

#define UNTIL(cond) do { \
  uint64_t deadline_ = sdk_now_ms() + WAIT_MS; \
  while (!(cond) && sdk_now_ms() < deadline_) { usleep(10000); } \
  CHECK(cond); } while (0)

static char *at(const char *leaf) {
  char *path = sdk_join(g_root, leaf);

  CHECK(path != NULL);

  return path;
}

static void write_random(const char *leaf, size_t len, unsigned seed) {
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
  int ca = 0;

  while (same && ca != EOF) {
    ca = fgetc(fa);
    same = ca == fgetc(fb);
  }

  if (fa != NULL) { fclose(fa); }

  if (fb != NULL) { fclose(fb); }

  return same;
}

static pudn_session *start(const char *name, uint64_t up) {
  char state[64], downloads[64];

  snprintf(state, sizeof(state), "%s-state", name);
  snprintf(downloads, sizeof(downloads), "%s-downloads", name);

  char *state_path = at(state);
  char *download_path = at(downloads);
  pudn_session *s = NULL;
  pudn_session_options options = { state_path, download_path, 0u, 0u, 1, 1, NULL, NULL, 0u, up, NULL };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);
  free(state_path);
  free(download_path);

  return s;
}

static pudn_object_info info_of(pudn_session *s, const char *id) {
  pudn_object_info info;

  CHECK(pudn_session_info(s, id, &info) == PUDN_SDK_OK);

  return info;
}

static int is_in(pudn_session *s, const char *id, int32_t state) { return info_of(s, id).state == state; }

/* Whether it has a thread, or work for one */
static int is_busy(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int busy = o->runner_live || o->checks || o->moves_to != NULL;

  pthread_mutex_unlock(&o->lock);

  return busy;
}

static char *share(pudn_session *s, const char *leaf, char id[PUDN_SDK_ID_BYTES]) {
  char *path = at(leaf);
  char *link = NULL;
  pudn_add_options options = { NULL, BLOCK_BYTES, 0, NULL, 0, PUDN_LOCATION_KEEP };

  CHECK(pudn_session_add_path(s, path, &options, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  CHECK(pudn_session_share_link(s, id, &link) == PUDN_SDK_OK);
  free(path);

  return link;
}

/* Asks for one thing about an object, whose id goes in the place of the first %s */
static int32_t manage(pudn_session *s, const char *action, const char *id, const char *members) {
  char request[1400];
  char *out = NULL;

  snprintf(request, sizeof(request), "{\"object\":\"%s\"%s%s}", id, members[0] != '\0' ? "," : "", members);

  int32_t rc = pudn_session_manage(s, action, request, &out);

  CHECK((out != NULL) == (rc == PUDN_SDK_OK));
  CHECK(out == NULL || strstr(out, id) != NULL);
  pudn_sdk_free(out);

  return rc;
}

static int32_t set_session(pudn_session *s, const char *action, const char *request) {
  char *out = NULL;
  int32_t rc = pudn_session_manage(s, action, request, &out);

  pudn_sdk_free(out);

  return rc;
}

/* A link to something that nobody has */
static void add_absent(pudn_session *s, unsigned number, char id[PUDN_SDK_ID_BYTES]) {
  char link[240];

  snprintf(link, sizeof(link), NOBODY, number, number);
  CHECK(pudn_session_add_link(s, link, NULL, id) == PUDN_SDK_OK);
}

static void test_requests(void) {
  char id[PUDN_SDK_ID_BYTES];
  pudn_session *s = start("asks", 0u);
  char *link = share(s, "folder", id);
  static const struct { const char *action; const char *members; int32_t rc; } ASKS[] = {
    { "nothing", "", PUDN_SDK_ERR_ARG }, { "limits", "\"download\":-1", PUDN_SDK_ERR_ARG }, { "limits", "\"upload\":\"fast\"", PUDN_SDK_ERR_ARG },
    { "goal", "\"ratio\":99999999", PUDN_SDK_ERR_ARG }, { "rank", "", PUDN_SDK_ERR_ARG }, { "rank", "\"priority\":\"best\"", PUDN_SDK_ERR_ARG },
    { "rank", "\"priority\":\"high\",\"files\":[3]", PUDN_SDK_ERR_ARG }, { "rank", "\"priority\":\"high\",\"files\":[]", PUDN_SDK_ERR_ARG },
    { "rank", "\"priority\":\"high\",\"files\":[-1]", PUDN_SDK_ERR_ARG }, { "turn", "\"to\":\"middle\"", PUDN_SDK_ERR_ARG },
    { "label", "", PUDN_SDK_ERR_ARG }, { "move", "\"folder\":\"near\"", PUDN_SDK_ERR_ARG }, { "move", "\"folder\":\"/\"", PUDN_SDK_ERR_ARG }
  };

  for (size_t i = 0u; i < sizeof(ASKS) / sizeof(ASKS[0]); ++i) {
    CHECK(manage(s, ASKS[i].action, id, ASKS[i].members) == ASKS[i].rc);
  }

  CHECK(manage(s, "label", "0123456789abcdef", "\"label\":\"x\"") == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(set_session(s, "label", "{\"label\":\"x\"}") == PUDN_SDK_ERR_ARG);
  CHECK(set_session(s, "queue", "[]") == PUDN_SDK_ERR_ARG && set_session(s, "queue", "{") == PUDN_SDK_ERR_ARG);
  CHECK(set_session(s, "queue", "{\"most\":-3}") == PUDN_SDK_ERR_ARG);

  /* A name that turns the direction of text is shown without that */
  CHECK(manage(s, "label", id, "\"label\":\"\\u202efilms\\n\"") == PUDN_SDK_OK && strcmp(info_of(s, id).label, "films") == 0);
  CHECK(manage(s, "label", id, "\"label\":\"\"") == PUDN_SDK_OK && info_of(s, id).label[0] == '\0');
  free(link);
  pudn_session_close(s);
}

static uint32_t count_side(pudn_session *s, char ids[][PUDN_SDK_ID_BYTES], uint32_t count, int side) {
  uint32_t found = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    sdk_object *o = sdk_object_find(s, ids[i]);

    CHECK(o != NULL);
    found += o->turn.side == side;
    sdk_object_release(o);
  }

  return found;
}

static int runs(pudn_session *s, char id[PUDN_SDK_ID_BYTES]) {
  return count_side(s, (char (*)[PUDN_SDK_ID_BYTES])id, 1u, QUEUE_RUNS) == 1u;
}

static uint32_t line_length(pudn_session *s, sdk_queue_side side) {
  pthread_mutex_lock(&s->queue.lock);

  uint32_t count = s->queue.lines[side].count;

  pthread_mutex_unlock(&s->queue.lock);

  return count;
}

/* The numbers of those that wait, as they stand in line */
static void line_of(pudn_session *s, char ids[][PUDN_SDK_ID_BYTES], uint32_t count, char out[16]) {
  uint32_t n = 0u;

  pthread_mutex_lock(&s->queue.lock);

  for (const sdk_object *o = s->queue.lines[QUEUE_WAITS].first; o != NULL; o = o->turn.next) {
    for (uint32_t i = 0u; i < count; ++i) {
      if (strcmp(ids[i], o->id) == 0) {
        out[n++] = (char)('0' + i);
      }
    }
  }

  pthread_mutex_unlock(&s->queue.lock);
  out[n] = '\0';
}

#define LINE(text) do { line_of(s, ids, COUNT, line); if (strcmp(line, text) != 0) { fprintf(stderr, "line %s\n", line); } CHECK(strcmp(line, text) == 0); } while (0)

static void test_queue(void) {
  enum { COUNT = 7 };

  char ids[COUNT][PUDN_SDK_ID_BYTES];
  char line[16];
  pudn_session *s = start("queue", 0u);

  CHECK(set_session(s, "queue", "{\"most\":2,\"patience\":600}") == PUDN_SDK_OK);

  for (unsigned i = 0u; i < COUNT; ++i) {
    add_absent(s, i + 1u, ids[i]);
    UNTIL(count_side(s, &ids[i], 1u, i < 2u ? QUEUE_RUNS : QUEUE_WAITS) == 1u);
    UNTIL(is_in(s, ids[i], i < 2u ? PUDN_STATE_RESOLVING : PUDN_STATE_QUEUED));
  }

  LINE("23456");

  /* One that waits has no thread */
  sdk_object *o = sdk_object_find(s, ids[4]);

  UNTIL(!is_busy(o));
  sdk_object_release(o);
  CHECK(manage(s, "turn", ids[6], "\"to\":\"first\"") == PUDN_SDK_OK);
  LINE("62345");
  CHECK(manage(s, "turn", ids[2], "\"to\":\"later\"") == PUDN_SDK_OK);
  LINE("63245");
  CHECK(manage(s, "turn", ids[5], "\"to\":\"earlier\"") == PUDN_SDK_OK && manage(s, "turn", ids[6], "\"to\":\"earlier\"") == PUDN_SDK_OK);
  LINE("63254");
  CHECK(manage(s, "turn", ids[3], "\"to\":\"last\"") == PUDN_SDK_OK && manage(s, "turn", ids[3], "\"to\":\"later\"") == PUDN_SDK_OK);
  LINE("62543");

  /* A place that is given back goes to the first in line */
  CHECK(pudn_session_pause(s, ids[0]) == PUDN_SDK_OK);
  UNTIL(runs(s, ids[6]));
  UNTIL(is_in(s, ids[6], PUDN_STATE_RESOLVING) && is_in(s, ids[0], PUDN_STATE_PAUSED));
  LINE("2543");

  /* One that is let go on takes the turn it had */
  CHECK(pudn_session_resume(s, ids[0]) == PUDN_SDK_OK);
  UNTIL(count_side(s, &ids[0], 1u, QUEUE_WAITS) == 1u);
  LINE("02543");
  CHECK(pudn_session_pause(s, ids[2]) == PUDN_SDK_OK);
  LINE("0543");
  CHECK(pudn_session_remove(s, ids[5], 0) == PUDN_SDK_OK);
  strcpy(ids[5], ids[2]);
  LINE("043");

  /* Out of turn, beside the others */
  CHECK(manage(s, "hurry", ids[3], "") == PUDN_SDK_OK);
  UNTIL(is_in(s, ids[3], PUDN_STATE_RESOLVING));
  CHECK(runs(s, ids[1]) && runs(s, ids[6]));
  LINE("04");
  CHECK(manage(s, "hurry", ids[2], "") == PUDN_SDK_OK);
  UNTIL(is_in(s, ids[2], PUDN_STATE_RESOLVING));

  /* With fewer places the last turns wait again, and those that were hurried stay */
  CHECK(set_session(s, "queue", "{\"most\":3,\"patience\":600}") == PUDN_SDK_OK);
  UNTIL(count_side(s, ids, COUNT, QUEUE_WAITS) == 3u);
  CHECK(runs(s, ids[3]) && runs(s, ids[2]) && runs(s, ids[6]));
  LINE("014");
  CHECK(set_session(s, "queue", "{\"most\":0}") == PUDN_SDK_OK);
  UNTIL(count_side(s, ids, COUNT, QUEUE_WAITS) == 0u);
  CHECK(pudn_session_pause(s, ids[2]) == PUDN_SDK_OK);

  int64_t first = info_of(s, ids[6]).turn;
  int64_t last = info_of(s, ids[4]).turn;

  CHECK(first < info_of(s, ids[0]).turn && last > info_of(s, ids[0]).turn);
  pudn_session_close(s);
  s = start("queue", 0u);
  CHECK(info_of(s, ids[6]).turn == first && info_of(s, ids[4]).turn == last);
  add_absent(s, 90u, ids[0]);
  CHECK(info_of(s, ids[0]).turn > last);
  pudn_session_close(s);
}

/* Downloads that nobody has do not keep one that somebody has from its turn */
static void test_patience(void) {
  char ids[3][PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("giver", 0u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("patient", 0u);

  CHECK(set_session(s, "queue", "{\"most\":1,\"patience\":1}") == PUDN_SDK_OK);

  for (unsigned i = 0u; i < 3u; ++i) {
    add_absent(s, i + 1u, ids[i]);
  }

  CHECK(pudn_session_add_link(s, link, NULL, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));

  /* The others go on taking turns */
  for (unsigned round = 0u; round < 2u; ++round) {
    for (unsigned i = 0u; i < 3u; ++i) {
      UNTIL(runs(s, ids[i]));
    }
  }

  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* A reader does not wait in line */
static void test_reader(void) {
  char first[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  uint8_t bytes[64];
  pudn_session *a = start("shower", 0u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("viewer", 0u);
  pudn_add_options held = { NULL, 0u, 0, NULL, PUDN_ADD_HELD, PUDN_LOCATION_KEEP };

  CHECK(set_session(s, "queue", "{\"most\":1,\"patience\":600}") == PUDN_SDK_OK);
  CHECK(pudn_session_add_link(s, link, &held, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PAUSED));

  /* It is known what it holds, and nothing of it is here */
  CHECK(info_of(s, id).file_count == FILES && info_of(s, id).done_blocks == 0u);

  char *place = NULL;

  CHECK(pudn_session_path(s, id, &place) == PUDN_SDK_ERR_NOT_FOUND);
  add_absent(s, 5u, first);
  UNTIL(is_in(s, first, PUDN_STATE_RESOLVING));
  CHECK(manage(s, "turn", id, "\"to\":\"last\"") == PUDN_SDK_OK);
  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
  UNTIL(count_side(s, &id, 1u, QUEUE_WAITS) == 1u);
  CHECK(pudn_session_read(s, id, 100u, sizeof(bytes), bytes) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  CHECK(is_in(s, first, PUDN_STATE_RESOLVING));
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* Looked at first, chosen from, and begun only in a later session */
static void test_held_over(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  char *files = NULL;
  pudn_session *a = start("keeper", 0u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("later", 0u);
  pudn_add_options held = { NULL, 0u, 0, NULL, PUDN_ADD_HELD, PUDN_LOCATION_KEEP };

  CHECK(pudn_session_add_link(s, link, &held, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PAUSED));
  CHECK(manage(s, "rank", id, "\"priority\":\"skip\",\"files\":[1]") == PUDN_SDK_OK);
  pudn_session_close(s);
  s = start("later", 0u);
  CHECK(is_in(s, id, PUDN_STATE_PAUSED));
  CHECK(info_of(s, id).file_count == FILES && info_of(s, id).done_blocks == 0u && info_of(s, id).done_bytes == 0u);
  CHECK(pudn_session_files_json(s, id, &files) == PUDN_SDK_OK && strstr(files, "\"priority\":\"skip\"") != NULL);
  pudn_sdk_free(files);
  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PARTIAL));
  CHECK(info_of(s, id).done_blocks > 0u && info_of(s, id).done_blocks < info_of(s, id).block_count);
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* The files that matter most are here before others begin, and the choice outlives the session */
static void test_ranks(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  char *files = NULL;
  pudn_session *a = start("ranker", 700000u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("ranked", 0u);
  pudn_add_options held = { NULL, 0u, 0, NULL, PUDN_ADD_HELD, PUDN_LOCATION_KEEP };

  CHECK(pudn_session_add_link(s, link, &held, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PAUSED));
  CHECK(manage(s, "rank", id, "\"priority\":\"low\",\"files\":[0]") == PUDN_SDK_OK);
  CHECK(manage(s, "rank", id, "\"priority\":\"high\",\"files\":[2]") == PUDN_SDK_OK);
  CHECK(manage(s, "rank", id, "\"priority\":\"skip\",\"files\":[1]") == PUDN_SDK_OK);
  CHECK(pudn_session_files_json(s, id, &files) == PUDN_SDK_OK);

  const char *low = strstr(files, "\"priority\":\"low\"");
  const char *skip = strstr(files, "\"priority\":\"skip\"");
  const char *high = strstr(files, "\"priority\":\"high\"");

  CHECK(low != NULL && skip > low && high > skip);
  pudn_sdk_free(files);

  sdk_object *o = sdk_object_find(s, id);
  uint32_t edge = pudn_descriptor_block_at(o->desc, o->desc->files[2].offset);
  uint32_t end = pudn_descriptor_block_at(o->desc, o->desc->files[1].offset);
  uint32_t total = o->desc->block_count;

  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);

  uint32_t early = 0u;
  uint32_t late = 0u;

  while (early < total - edge && info_of(s, id).state != PUDN_STATE_PARTIAL) {
    pthread_mutex_lock(&o->lock);
    early = 0u;
    late = 0u;

    for (uint32_t b = 0u; b < total; ++b) {
      early += b >= edge && o->have[b];
      late += b < end && (o->have[b] || o->in_flight[b] > 0u);
    }

    CHECK(early + 34u >= total - edge || late == 0u); /* What is asked for already may still be on its way */
    pthread_mutex_unlock(&o->lock);
    usleep(5000);
  }

  CHECK(late < end);
  sdk_object_release(o);
  CHECK(pudn_session_pause(s, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PAUSED));
  pudn_session_close(s);
  s = start("ranked", 0u);
  CHECK(pudn_session_files_json(s, id, &files) == PUDN_SDK_OK);
  CHECK(strstr(files, "\"priority\":\"low\"") != NULL && strstr(files, "\"priority\":\"skip\"") != NULL && strstr(files, "\"priority\":\"high\"") != NULL);
  pudn_sdk_free(files);
  pudn_session_set_limits(a, 0u, 0u);
  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PARTIAL));
  CHECK(manage(s, "rank", id, "\"priority\":\"normal\"") == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* One object is slow and the one beside it is not */
static void test_limits(void) {
  char slow_id[PUDN_SDK_ID_BYTES], fast_id[PUDN_SDK_ID_BYTES], slow[PUDN_SDK_ID_BYTES], fast[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("limiter", 0u);
  char *slow_link = share(a, "one.bin", slow_id);
  char *fast_link = share(a, "two.bin", fast_id);
  pudn_session *s = start("limited", 0u);
  pudn_add_options paused = { NULL, 0u, 0, NULL, PUDN_ADD_PAUSED, PUDN_LOCATION_KEEP };

  CHECK(pudn_session_add_link(s, slow_link, &paused, slow) == PUDN_SDK_OK);
  CHECK(manage(s, "limits", slow, "\"download\":400000") == PUDN_SDK_OK);

  uint64_t began = sdk_now_ms();

  CHECK(pudn_session_resume(s, slow) == PUDN_SDK_OK);
  CHECK(pudn_session_add_link(s, fast_link, NULL, fast) == PUDN_SDK_OK);
  UNTIL(is_in(s, fast, PUDN_STATE_SEEDING));

  uint64_t fast_ms = sdk_now_ms() - began;

  UNTIL(is_in(s, slow, PUDN_STATE_SEEDING));

  uint64_t slow_ms = sdk_now_ms() - began;

  CHECK(slow_ms > 2000u && fast_ms < slow_ms); /* Its 1.2 MB take three seconds at 0.4 MB each second */
  CHECK(info_of(s, slow).download_limit == 400000u && info_of(s, fast).download_limit == 0u);

  /* The one who gives can slow a single object down as well */
  CHECK(pudn_session_remove(s, slow, 1) == PUDN_SDK_OK);
  CHECK(manage(a, "limits", slow_id, "\"upload\":400000") == PUDN_SDK_OK);
  began = sdk_now_ms();
  CHECK(pudn_session_add_link(s, slow_link, NULL, slow) == PUDN_SDK_OK);
  UNTIL(is_in(s, slow, PUDN_STATE_SEEDING));
  CHECK(sdk_now_ms() - began > 2000u);
  pudn_session_close(a);
  a = start("limiter", 0u);
  CHECK(info_of(a, slow_id).upload_limit == 400000u);
  free(slow_link);
  free(fast_link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* A download is shared until it gave enough, and one that a person shares never stops by the usual goal */
static void test_goals(void) {
  char seed_id[PUDN_SDK_ID_BYTES], b_id[PUDN_SDK_ID_BYTES], c_id[PUDN_SDK_ID_BYTES];
  char *link_of_b = NULL;
  pudn_session *a = start("origin", 0u);
  char *link = share(a, "one.bin", seed_id);

  CHECK(set_session(a, "goal", "{\"ratio\":50}") == PUDN_SDK_OK);

  pudn_session *b = start("sharer", 0u);

  CHECK(set_session(b, "goal", "{\"ratio\":100}") == PUDN_SDK_OK);
  CHECK(pudn_session_add_link(b, link, NULL, b_id) == PUDN_SDK_OK);
  UNTIL(is_in(b, b_id, PUDN_STATE_SEEDING));
  CHECK(info_of(b, b_id).finished_at >= info_of(b, b_id).added_at && info_of(b, b_id).added_at > 0);
  CHECK(pudn_session_share_link(b, b_id, &link_of_b) == PUDN_SDK_OK);

  pudn_session *c = start("last", 0u);

  pudn_session_close(a);
  CHECK(pudn_session_add_link(c, link_of_b, NULL, c_id) == PUDN_SDK_OK);
  UNTIL(is_in(c, c_id, PUDN_STATE_SEEDING));
  UNTIL(is_in(b, b_id, PUDN_STATE_PAUSED));
  CHECK(info_of(b, b_id).goal_met && info_of(b, b_id).uploaded_bytes >= info_of(b, b_id).total_bytes);

  /* Let go on by a person, it is not stopped again, also not after a restart */
  CHECK(pudn_session_resume(b, b_id) == PUDN_SDK_OK);
  UNTIL(is_in(b, b_id, PUDN_STATE_SEEDING));
  pudn_session_close(b);
  b = start("sharer", 0u);
  CHECK(set_session(b, "goal", "{\"ratio\":100}") == PUDN_SDK_OK);
  UNTIL(is_in(b, b_id, PUDN_STATE_SEEDING));
  usleep(2500000);
  CHECK(is_in(b, b_id, PUDN_STATE_SEEDING));

  /* A goal of its own begins anew, and time is one as well */
  CHECK(manage(b, "goal", b_id, "\"seconds\":1") == PUDN_SDK_OK && info_of(b, b_id).has_goal);
  UNTIL(is_in(b, b_id, PUDN_STATE_PAUSED));
  CHECK(manage(b, "goal", b_id, "\"usual\":true") == PUDN_SDK_OK && !info_of(b, b_id).has_goal && !info_of(b, b_id).goal_met);
  a = start("origin", 0u);
  CHECK(set_session(a, "goal", "{\"ratio\":1,\"seconds\":1}") == PUDN_SDK_OK);
  UNTIL(is_in(a, seed_id, PUDN_STATE_SEEDING));
  usleep(2500000);
  CHECK(is_in(a, seed_id, PUDN_STATE_SEEDING));
  free(link);
  free(link_of_b);
  pudn_session_close(c);
  pudn_session_close(b);
  pudn_session_close(a);
}

static void spoil(const char *path) {
  FILE *fp = fopen(path, "r+b");

  CHECK(fp != NULL && fseek(fp, 200000, SEEK_SET) == 0 && fputs("spoiled", fp) >= 0 && fclose(fp) == 0);
}

static void expect_folder(pudn_session *s, const char *id) {
  static const char *const NAMES[FILES] = { "a.bin", "b.bin", "c.bin" };
  char *path = NULL;

  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK);

  for (uint32_t i = 0u; i < FILES; ++i) {
    char leaf[64];

    snprintf(leaf, sizeof(leaf), "folder/%s", NAMES[i]);

    char *got = sdk_join(path, NAMES[i]);
    char *want = at(leaf);

    CHECK(same_file(got, want));
    free(got);
    free(want);
  }

  free(path);
}

static void test_check(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], own_id[PUDN_SDK_ID_BYTES];
  char *path = NULL;
  pudn_session *a = start("keeper", 0u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("checker", 0u);

  CHECK(manage(s, "check", "0123456789abcdef", "") == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(pudn_session_add_link(s, link, NULL, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK);

  /* One file is damaged and one is gone */
  char *first = sdk_join(path, "a.bin");
  char *second = sdk_join(path, "b.bin");

  spoil(first);
  CHECK(unlink(second) == 0);
  CHECK(manage(s, "check", id, "") == PUDN_SDK_OK);

  sdk_object *o = sdk_object_find(s, id);

  UNTIL(!is_busy(o) && is_in(s, id, PUDN_STATE_SEEDING));
  sdk_object_release(o);
  expect_folder(s, id);

  /* A paused one is checked and stays paused */
  CHECK(pudn_session_pause(s, id) == PUDN_SDK_OK);
  spoil(first);
  CHECK(manage(s, "check", id, "") == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_PAUSED) && info_of(s, id).done_blocks + 1u == info_of(s, id).block_count);
  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  expect_folder(s, id);

  /* What a person shares is never written to */
  char *mine = share(s, "own.bin", own_id);
  char *own = at("own.bin");

  spoil(own);

  struct stat before;
  struct stat after;

  CHECK(stat(own, &before) == 0);
  CHECK(manage(s, "check", own_id, "") == PUDN_SDK_OK);
  UNTIL(is_in(s, own_id, PUDN_STATE_ERROR));
  CHECK(stat(own, &after) == 0 && before.st_size == after.st_size && before.st_mtime == after.st_mtime);
  free(mine);
  free(own);
  free(first);
  free(second);
  free(path);
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

static int never(void *user) {
  (void)user;

  return 0;
}

static int32_t at_once(void *user) {
  (void)user;

  return 1;
}

static void test_move(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  char members[700];
  char *path = NULL;
  char *old = NULL;
  pudn_session *a = start("mover", 900000u);
  char *link = share(a, "folder", seed_id);
  char *other = at("other/place");

  snprintf(members, sizeof(members), "\"folder\":\"%s\"", other);
  CHECK(manage(a, "move", seed_id, members) == PUDN_SDK_ERR_ARG); /* These are files of the person here */

  pudn_session *s = start("moved", 0u);

  CHECK(pudn_session_add_link(s, link, NULL, id) == PUDN_SDK_OK);
  UNTIL(info_of(s, id).done_blocks > 3u);

  /* In the middle of the download, which goes on at the new place */
  CHECK(pudn_session_path(s, id, &old) == PUDN_SDK_OK);

  uint32_t before = info_of(s, id).done_blocks;

  CHECK(manage(s, "move", id, members) == PUDN_SDK_OK);
  UNTIL(access(old, F_OK) != 0);
  CHECK(info_of(s, id).done_blocks >= before);
  pudn_session_set_limits(a, 0u, 0u);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK && strstr(path, "other/place/folder") != NULL && strstr(path, ".pudnpart") == NULL);
  expect_folder(s, id);
  free(old);
  old = path;

  /* Where it is already, or inside of itself */
  CHECK(manage(s, "move", id, members) == PUDN_SDK_OK);
  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK && strcmp(path, old) == 0);
  free(path);
  snprintf(members, sizeof(members), "\"folder\":\"%s/inner\"", old);
  CHECK(manage(s, "move", id, members) == PUDN_SDK_ERR_ARG);
  CHECK(manage(s, "move", id, "\"folder\":\"/dev/null/x\"") == PUDN_SDK_ERR_IO);

  /* Paused, and beside a folder with the same name */
  char *taken = at("third/folder");

  CHECK(sdk_make_folder(taken) == PUDN_SDK_OK);
  free(taken);
  free(other);
  other = at("third");
  snprintf(members, sizeof(members), "\"folder\":\"%s\"", other);
  CHECK(pudn_session_pause(s, id) == PUDN_SDK_OK && manage(s, "move", id, members) == PUDN_SDK_OK);
  UNTIL(access(old, F_OK) != 0 && is_in(s, id, PUDN_STATE_PAUSED));
  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK && strstr(path, "third/folder (2)") != NULL);
  expect_folder(s, id);

  /* To another disk the files are copied, and a copy that stops leaves nothing */
  sdk_object *o = sdk_object_find(s, id);
  char *far = at("far");

  CHECK(sdk_storage_copy(o->desc, path, far, at_once, NULL) == PUDN_SDK_ERR_CANCELLED && access(far, F_OK) != 0);
  CHECK(sdk_storage_copy(o->desc, path, far, never, NULL) == PUDN_SDK_OK);

  char *copied = at("far/c.bin");
  char *source = at("folder/c.bin");

  CHECK(same_file(copied, source));
  free(source);
  free(copied);
  free(far);
  sdk_object_release(o);
  free(path);
  free(old);
  free(other);
  pudn_session_close(s);

  /* It is still there afterwards */
  s = start("moved", 0u);
  CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
  UNTIL(is_in(s, id, PUDN_STATE_SEEDING));
  expect_folder(s, id);
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

static void test_details(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], absent[PUDN_SDK_ID_BYTES];
  char *text = NULL;
  pudn_session *a = start("teller", 1200000u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("asker", 0u);

  CHECK(pudn_session_details_json(s, "none", &text) == PUDN_SDK_ERR_NOT_FOUND && text == NULL);
  add_absent(s, 3u, absent);
  CHECK(pudn_session_details_json(s, absent, &text) == PUDN_SDK_OK && strstr(text, "\"map\":\"\"") != NULL);

  const char *home = strstr(text, "\"folder\":\"/");

  CHECK(home != NULL && strchr(home + strlen("\"folder\":\""), '"') > home + strlen("\"folder\":\"/"));
  pudn_sdk_free(text);
  CHECK(pudn_session_add_link(s, link, NULL, id) == PUDN_SDK_OK);
  UNTIL(info_of(s, id).done_blocks > 5u);
  CHECK(pudn_session_details_json(s, id, &text) == PUDN_SDK_OK);
  CHECK(strstr(text, "\"copies\":100") != NULL && strstr(text, "\"kind\":\"direct\"") != NULL && strstr(text, "\"active\":true") != NULL);
  CHECK(strstr(text, "\"givenBytes\":0,") == NULL && strchr(strstr(text, "\"map\":\""), '9') != NULL);
  pudn_sdk_free(text);
  CHECK(pudn_session_pause(s, id) == PUDN_SDK_OK && manage(s, "label", id, "\"label\":\"Work\"") == PUDN_SDK_OK);
  pudn_session_close(s);
  s = start("asker", 0u);
  CHECK(strcmp(info_of(s, id).label, "Work") == 0 && info_of(s, id).added_at > 0 && info_of(s, id).finished_at == 0);
  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

typedef struct { pudn_session *s; const char *id; int pauses; unsigned rounds; } mover;

/* Asks for one place and the other in turn, and for the second one last */
static void *mover_main(void *arg) {
  const mover *m = (const mover *)arg;
  char members[2][700];

  for (unsigned i = 0u; i < 2u; ++i) {
    char *place = at(i == 0u ? "to/one" : "to/two");

    snprintf(members[i], sizeof(members[i]), "\"folder\":\"%s\"", place);
    free(place);
  }

  for (unsigned i = 0u; i < m->rounds * 2u; ++i) {
    if (m->pauses) {
      CHECK(pudn_session_pause(m->s, m->id) == PUDN_SDK_OK && pudn_session_resume(m->s, m->id) == PUDN_SDK_OK);
    }

    CHECK(manage(m->s, "move", m->id, members[i % 2u]) == PUDN_SDK_OK);

    if (m->pauses) {
      usleep(3000);
    }
  }

  return NULL;
}

static int is_at(pudn_session *s, const char *id, const char *place) {
  char *path = NULL;
  int found = pudn_session_path(s, id, &path) == PUDN_SDK_OK && strstr(path, place) != NULL;

  pudn_sdk_free(path);

  return found;
}

/* The place asked for last is where the files are, whether they are about to begin or on their way */
static void test_restless_place(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("still", 0u);
  char *link = share(a, "folder", seed_id);
  pudn_session *s = start("restless", 0u);
  pudn_add_options held = { NULL, 0u, 0, NULL, PUDN_ADD_HELD, PUDN_LOCATION_KEEP };

  for (unsigned round = 0u; round < 8u; ++round) {
    pthread_t hand;

    CHECK(pudn_session_add_link(s, link, &held, id) == PUDN_SDK_OK);
    UNTIL(is_in(s, id, PUDN_STATE_PAUSED));

    mover m = { s, id, round % 2u == 1u, round % 2u == 1u ? 12u : 150u };

    CHECK(pthread_create(&hand, NULL, mover_main, &m) == 0);
    CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK);
    pthread_join(hand, NULL);
    UNTIL(is_in(s, id, PUDN_STATE_SEEDING) && is_at(s, id, "to/two/"));
    expect_folder(s, id);
    CHECK(pudn_session_remove(s, id, 1) == PUDN_SDK_OK);
  }

  free(link);
  pudn_session_close(s);
  pudn_session_close(a);
}

/* Orders, moves and changes of the limit by many hands at once */
static void *restless_main(void *arg) {
  pudn_session *s = ((void **)arg)[0];

  char (*ids)[PUDN_SDK_ID_BYTES] = ((void **)arg)[1];

  static const char *const PLACES[] = { "\"to\":\"first\"", "\"to\":\"later\"", "\"to\":\"earlier\"", "\"to\":\"last\"" };
  unsigned random = (unsigned)(uintptr_t)((void **)arg)[2];

  for (unsigned i = 0u; i < 150u; ++i) {
    random = random * 1664525u + 1013904223u;

    const char *id = ids[(random >> 8) % 20u];

    switch ((random >> 16) % 5u) {
      case 0u: CHECK(pudn_session_pause(s, id) == PUDN_SDK_OK); break;

      case 1u: CHECK(pudn_session_resume(s, id) == PUDN_SDK_OK); break;

      case 2u: sdk_queue_limit(s, 1u + (random >> 20) % 6u, 600000u); break;

      case 3u: CHECK(manage(s, "hurry", id, "") == PUDN_SDK_OK); break;

      default: CHECK(manage(s, "turn", id, PLACES[(random >> 20) % 4u]) == PUDN_SDK_OK); break;
    }
  }

  return NULL;
}

static void test_many_hands(void) {
  enum { COUNT = 20, HANDS = 4 };

  char ids[COUNT][PUDN_SDK_ID_BYTES];
  pthread_t hands[HANDS];
  void *args[HANDS][3];
  pudn_session *s = start("hands", 0u);

  for (unsigned i = 0u; i < COUNT; ++i) {
    add_absent(s, i + 1u, ids[i]);
  }

  for (uintptr_t i = 0u; i < HANDS; ++i) {
    args[i][0] = s;
    args[i][1] = ids;
    args[i][2] = (void *)(i + 1u);
    CHECK(pthread_create(&hands[i], NULL, restless_main, args[i]) == 0);
  }

  for (unsigned i = 0u; i < HANDS; ++i) {
    pthread_join(hands[i], NULL);
  }

  for (unsigned i = 0u; i < COUNT; ++i) {
    CHECK(pudn_session_pause(s, ids[i]) == PUDN_SDK_OK);
  }

  UNTIL(count_side(s, ids, COUNT, QUEUE_OUT) == COUNT);
  sdk_queue_limit(s, 3u, 600000u);

  for (unsigned i = 0u; i < COUNT; ++i) {
    CHECK(pudn_session_resume(s, ids[i]) == PUDN_SDK_OK);
  }

  /* No place was lost and none was given twice */
  UNTIL(count_side(s, ids, COUNT, QUEUE_RUNS) == 3u && count_side(s, ids, COUNT, QUEUE_WAITS) == COUNT - 3u);
  CHECK(line_length(s, QUEUE_RUNS) == 3u && line_length(s, QUEUE_WAITS) == COUNT - 3u);

  for (unsigned i = 0u; i < COUNT; ++i) {
    CHECK(pudn_session_remove(s, ids[i], 0) == PUDN_SDK_OK);
  }

  CHECK(line_length(s, QUEUE_RUNS) == 0u && line_length(s, QUEUE_WAITS) == 0u);
  pudn_session_close(s);
}

int main(int argc, char **argv) {
  static const struct { const char *name; void (*run)(void); } TESTS[] = {
    { "requests, good and bad", test_requests }, { "turns in the line of downloads", test_queue },
    { "downloads that nobody has let others go", test_patience }, { "a reader does not wait", test_reader },
    { "held over to a later session", test_held_over }, { "files that matter more", test_ranks }, { "a speed for one object", test_limits },
    { "shared for as long as wanted", test_goals }, { "damaged and missing files", test_check },
    { "files go to another folder", test_move }, { "sources, copies and what is here", test_details },
    { "a place that keeps changing", test_restless_place }, { "many hands at once", test_many_hands }
  };

  if (argc != 2 && argc != 3) {
    return 2;
  }

  signal(SIGPIPE, SIG_IGN);
  snprintf(g_root, sizeof(g_root), "%s", argv[1]);

  char *folder = at("folder");

  CHECK(sdk_make_folder(folder) == PUDN_SDK_OK);
  free(folder);
  write_random("folder/a.bin", 3000000u, 1u);
  write_random("folder/b.bin", 700000u, 2u);
  write_random("folder/c.bin", 2300000u, 3u);
  write_random("one.bin", 1200000u, 4u);
  write_random("two.bin", 1200000u, 5u);
  write_random("own.bin", 600000u, 6u);

  for (size_t i = 0u; i < sizeof(TESTS) / sizeof(TESTS[0]); ++i) {
    uint64_t began = sdk_now_ms();

    if (argc == 3 && strstr(TESTS[i].name, argv[2]) == NULL) {
      continue; /* Only the tests whose name contains the second argument */
    }

    TESTS[i].run();
    printf("ok  %-42s %llu ms\n", TESTS[i].name, (unsigned long long)(sdk_now_ms() - began));
    fflush(stdout);
  }

  printf("%d checks passed\n", g_checks);

  return 0;
}
