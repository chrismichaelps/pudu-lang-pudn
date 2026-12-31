/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Runs whole sessions against each other over loopback and checks what a user
 * would notice: right bytes, right places, and nothing leaked or lost.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "engine.h"
#include "web.h"

#define WAIT_MS 60000u
#define BIG_BYTES 6000000u
#define SMALL_BYTES 700000u

static char g_root[512];
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { \
  fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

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

static pudn_session *start(const char *name, uint64_t up, const char *relay) {
  char state[64], downloads[64];

  snprintf(state, sizeof(state), "%s-state", name);
  snprintf(downloads, sizeof(downloads), "%s-downloads", name);

  char *state_path = at(state);
  char *download_path = at(downloads);
  pudn_session *s = NULL;
  pudn_session_options options = { state_path, download_path, 0u, 0u, 1, 1, NULL, relay, 0u, up, NULL };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);

  pudn_session *second = NULL;

  CHECK(pudn_session_open(&options, &second) == PUDN_SDK_ERR_BUSY);
  free(state_path);
  free(download_path);

  return s;
}

static pudn_object_info info_of(pudn_session *s, const char *id) {
  pudn_object_info info;

  CHECK(pudn_session_info(s, id, &info) == PUDN_SDK_OK);

  return info;
}

/* The last of what a session did, for a failure that only another machine shows */
static void tell_activity(pudn_session *s) {
  char *text = NULL;

  if (pudn_session_activity_json(s, 0u, "", &text) == PUDN_SDK_OK) {
    size_t len = strlen(text);

    fprintf(stderr, "%.1500s\n...\n%s\n", text, len > 9000u ? text + len - 9000u : text);
    pudn_sdk_free(text);
  }
}

static pudn_object_info wait_state(pudn_session *s, const char *id, int32_t state) {
  uint64_t deadline = sdk_now_ms() + WAIT_MS;
  pudn_object_info info = info_of(s, id);

  while (info.state != state && sdk_now_ms() < deadline) {
    usleep(20000);
    info = info_of(s, id);
  }

  if (info.state != state) {
    fprintf(stderr, "stuck in %s (%s), wanted %s\n", pudn_state_name(info.state), info.error, pudn_state_name(state));
    tell_activity(s);
  }

  CHECK(info.state == state);

  return info;
}

static char *share(pudn_session *s, const char *leaf, char id[PUDN_SDK_ID_BYTES]) {
  char *path = at(leaf);
  char *link = NULL;
  pudn_add_options options = { NULL, 65536u, 0, NULL, 0, PUDN_LOCATION_KEEP };

  CHECK(pudn_session_add_path(s, path, &options, id) == PUDN_SDK_OK);
  (void)wait_state(s, id, PUDN_STATE_SEEDING);
  CHECK(pudn_session_share_link(s, id, &link) == PUDN_SDK_OK);
  free(path);

  return link;
}

static void expect_same(pudn_session *s, const char *id, const char *source, const char *tail) {
  char *path = NULL;

  CHECK(pudn_session_path(s, id, &path) == PUDN_SDK_OK);

  char *got = tail[0] != '\0' ? sdk_join(path, tail) : sdk_strdup(path);
  char *want = at(source);

  CHECK(same_file(got, want));
  free(got);
  free(want);
  free(path);
}

/* One raw gateway request; returns the status and the body length received */
static int http(pudn_session *s, const char *method, const char *path, const char *headers, const char *body, char *out, size_t cap) {
  char head[4096];
  size_t got = 0u;
  int status = 0;
  int fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, pudn_session_gateway_port(s), 2000);

  CHECK(fd >= 0);

  int len = snprintf(head, sizeof(head), "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: %zu\r\n%s\r\n%s", method, path, strlen(body), headers, body);

  CHECK(pudn_net_send_all(fd, head, (size_t)len) == PUDN_PLAYER_OK);

  ssize_t n = 0;

  while (got + 1u < cap && (n = recv(fd, out + got, cap - 1u - got, 0)) > 0) {
    got += (size_t)n;
  }

  out[got] = '\0';
  close(fd);
  (void)sscanf(out, "HTTP/1.1 %d", &status);

  return status;
}

static void test_transfer_and_restart(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], again[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("a", 1500000u, NULL);
  char *link = share(a, "folder", seed_id);
  pudn_session *b = start("b", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  CHECK(pudn_session_add_link(b, link, NULL, again) == PUDN_SDK_OK && strcmp(id, again) == 0);

  while (info_of(b, id).done_blocks < 10u) {
    usleep(10000);
  }

  CHECK(pudn_session_pause(b, id) == PUDN_SDK_OK);

  uint32_t before = wait_state(b, id, PUDN_STATE_PAUSED).done_blocks;

  usleep(500000);
  CHECK(info_of(b, id).done_blocks == before);
  CHECK(before < info_of(b, id).block_count);
  pudn_session_close(b);
  b = start("b", 0u, NULL);

  pudn_object_info info = info_of(b, id);

  CHECK(info.state == PUDN_STATE_PAUSED && info.done_blocks == before);
  pudn_session_set_limits(a, 0u, 0u);
  CHECK(pudn_session_resume(b, id) == PUDN_SDK_OK);
  info = wait_state(b, id, PUDN_STATE_SEEDING);
  CHECK(info.done_bytes == info.total_bytes);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
  expect_same(b, id, "folder/small.mp4", "small.mp4");

  /* The second copy never replaces the first, and removal spares shared files */
  CHECK(pudn_session_remove(b, id, 0) == PUDN_SDK_OK);
  CHECK(pudn_session_info(b, id, &info) == PUDN_SDK_ERR_NOT_FOUND);
  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);

  char *path = NULL;

  CHECK(pudn_session_path(b, id, &path) == PUDN_SDK_OK && strstr(path, "folder (2)") != NULL);
  CHECK(pudn_session_remove(b, id, 1) == PUDN_SDK_OK && access(path, F_OK) != 0);
  free(path);
  CHECK(pudn_session_remove(a, seed_id, 1) == PUDN_SDK_OK);
  path = at("folder/small.mp4");
  CHECK(access(path, F_OK) == 0);
  free(path);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
}

/* The groups agree with a plain recount after every step, and the rarest is one that nothing free is rarer than */
static void test_choice(void) {
  enum { BLOCKS = 60, SOURCES = 20 };

  sdk_choice *c = sdk_choice_new(BLOCKS);
  uint8_t map[BLOCKS], held[SOURCES][BLOCKS];
  choice_state states[BLOCKS];
  choice_order orders[BLOCKS];
  uint32_t holders[BLOCKS] = { 0u };
  uint32_t block = 0u, count = 1u, random = 5u;

  CHECK(c != NULL);
  memset(map, 1, sizeof(map));
  memset(held, 0, sizeof(held));

  for (uint32_t i = 0u; i < BLOCKS; ++i) {
    states[i] = CHOICE_NONE;
    orders[i] = CHOICE_USUAL;
  }

  CHECK(!sdk_choice_rarest(c, map, 0u, &block) && sdk_choice_asked(c, &count) != NULL && count == 0u);

  for (uint32_t step = 0u; step < 20000u; ++step) {
    random = random * 1664525u + 1013904223u;

    uint32_t b = (random >> 8) % BLOCKS, s = (random >> 16) % SOURCES;

    if (step % 3u == 0u) {
      states[b] = (choice_state)((random >> 24) % 3u);
      sdk_choice_set(c, b, states[b]);
    } else if (step % 7u == 0u) {
      orders[b] = (choice_order)((random >> 24) % SDK_CHOICE_ORDERS);
      sdk_choice_prefer(c, b, orders[b]);
    } else {
      (held[s][b] ? sdk_choice_lose : sdk_choice_gain)(c, b);
      holders[b] += held[s][b] ? -1u : 1u;
      held[s][b] ^= 1u;
    }

    map[(random >> 12) % BLOCKS] ^= 1u;

    uint32_t least = UINT32_MAX, asked = 0u;

    for (uint32_t i = 0u; i < BLOCKS; ++i) {
      uint32_t rank = holders[i] == 0u ? SDK_CHOICE_HOLDERS + 1u : holders[i] < SDK_CHOICE_HOLDERS ? holders[i] : SDK_CHOICE_HOLDERS;

      rank += orders[i] * 100u;
      least = states[i] == CHOICE_FREE && map[i] && rank < least ? rank : least;
      asked += states[i] == CHOICE_ASKED;
      CHECK(sdk_choice_holders(c, i) == holders[i]);
    }

    int found = sdk_choice_rarest(c, map, random, &block);

    CHECK(found == (least != UINT32_MAX));

    if (found) {
      uint32_t rank = holders[block] == 0u ? SDK_CHOICE_HOLDERS + 1u : holders[block] < SDK_CHOICE_HOLDERS ? holders[block] : SDK_CHOICE_HOLDERS;

      rank += orders[block] * 100u;
      CHECK(states[block] == CHOICE_FREE && map[block] && rank == least);
    }

    const uint32_t *list = sdk_choice_asked(c, &count);
    uint32_t open = 0u;

    for (uint32_t i = 0u; i < BLOCKS; ++i) {
      open += states[i] != CHOICE_NONE;
    }

    CHECK(count == asked && sdk_choice_open(c) == open);

    for (uint32_t i = 0u; i < count; ++i) {
      CHECK(states[list[i]] == CHOICE_ASKED);
    }
  }

  sdk_choice_free(c);
}

/* What two sources hold waits while there is something that only one of them does */
static void test_rarest(void) {
  char seed_id[PUDN_SDK_ID_BYTES], half_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("rare-a", 0u, NULL);
  char *link = share(a, "folder", seed_id);
  pudn_session *b = start("rare-b", 0u, NULL);
  uint32_t big = 0u;

  CHECK(pudn_session_add_link(b, link, NULL, half_id) == PUDN_SDK_OK);

  while (info_of(b, half_id).block_count == 0u) {
    usleep(10000);
  }

  CHECK(pudn_session_select(b, half_id, &big, 1u) == PUDN_SDK_OK);
  (void)wait_state(b, half_id, PUDN_STATE_PARTIAL);
  pudn_session_set_limits(a, 0u, 400000u);
  pudn_session_set_limits(b, 0u, 400000u);

  char *link_b = NULL;

  CHECK(pudn_session_share_link(b, half_id, &link_b) == PUDN_SDK_OK);

  pudn_session *c = start("rare-c", 0u, NULL);

  CHECK(pudn_session_add_link(c, link_b, NULL, id) == PUDN_SDK_OK);

  sdk_object *o = NULL;
  uint32_t ones = 0u, twos = 0u, total = 0u;
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while ((ones == 0u || twos == 0u) && sdk_now_ms() < deadline) {
    usleep(5000);
    o = o != NULL ? o : sdk_object_find(c, id);
    ones = twos = 0u;
    pthread_mutex_lock(&o->lock);
    total = o->desc != NULL ? o->desc->block_count : 0u;

    for (uint32_t i = 0u; i < total; ++i) {
      ones += sdk_choice_holders(o->choice, i) == 1u;
      twos += sdk_choice_holders(o->choice, i) == 2u;
    }

    pthread_mutex_unlock(&o->lock);
  }

  CHECK(ones > 0u && twos > ones);

  /* The full source is asked for its own blocks before those that are elsewhere too */
  uint8_t map[256];
  uint32_t next = 0u;

  CHECK(total <= sizeof(map));
  memset(map, 1, sizeof(map));
  pthread_mutex_lock(&o->lock);

  uint32_t free_ones = 0u;

  for (uint32_t i = 0u; i < total; ++i) {
    free_ones += !o->have[i] && o->in_flight[i] == 0u && sdk_choice_holders(o->choice, i) == 1u;
  }

  CHECK(free_ones == 0u || (sdk_choice_rarest(o->choice, map, 3u, &next) && sdk_choice_holders(o->choice, next) == 1u));
  pthread_mutex_unlock(&o->lock);
  pudn_session_set_limits(a, 0u, 0u);
  pudn_session_set_limits(b, 0u, 0u);
  (void)wait_state(c, id, PUDN_STATE_SEEDING);
  expect_same(c, id, "folder/small.mp4", "small.mp4");

  /* Nobody is counted any more once every connection has ended */
  deadline = sdk_now_ms() + WAIT_MS;

  uint32_t left = 1u;

  while (left > 0u && sdk_now_ms() < deadline) {
    usleep(5000);
    left = 0u;
    pthread_mutex_lock(&o->lock);

    for (uint32_t i = 0u; i < total; ++i) {
      left += sdk_choice_holders(o->choice, i);
    }

    pthread_mutex_unlock(&o->lock);
  }

  CHECK(left == 0u);
  sdk_object_release(o);
  free(link);
  free(link_b);
  pudn_session_close(c);
  pudn_session_close(b);
  pudn_session_close(a);
}

/* Seats everyone who deserves it, as a download does */
static uint32_t seat_all(sdk_candidate *all, uint32_t count, uint32_t places, uint64_t now) {
  uint32_t seated = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    seated += all[i].rank->seated != 0;
  }

  while (seated < places) {
    uint32_t next = sdk_rank_next(all, count, now);

    if (next == count) {
      break;
    }

    sdk_rank_seat(all[next].rank, now);
    all[next].waits = 0;
    ++seated;
  }

  return seated;
}

static void unseat_asked(sdk_candidate *all, uint32_t count, uint64_t now) {
  for (uint32_t i = 0u; i < count; ++i) {
    if (all[i].rank->leaves) {
      sdk_rank_leave(all[i].rank, now);
      all[i].waits = 1;
    }
  }
}

/* Twenty slow sources come before two fast ones, and only eight have a place at a time */
static void test_rank(void) {
  enum { SOURCES = 22, PLACES = 8, SLOW = 20 };

  sdk_rank ranks[SOURCES];
  sdk_candidate all[SOURCES];
  uint64_t now = 1000u;

  memset(ranks, 0, sizeof(ranks));

  for (uint32_t i = 0u; i < SOURCES; ++i) {
    all[i] = (sdk_candidate) { &ranks[i], 1, 0 };
  }

  CHECK(seat_all(all, SOURCES, PLACES, now) == PLACES);
  CHECK(ranks[0].seated && ranks[PLACES - 1].seated && !ranks[PLACES].seated); /* Of equals the first come first */
  CHECK(sdk_rank_swap(all, SOURCES, PLACES, now + 100u) == 0u); /* Too early to judge anybody */

  for (uint32_t second = 0u; second < 20u; ++second) {
    now += 1000u;

    for (uint32_t i = 0u; i < SOURCES; ++i) {
      for (uint32_t k = 0u; ranks[i].seated && k < (i < SLOW ? 1u : 40u); ++k) {
        sdk_rank_gave(&ranks[i], 65536u);
      }
    }

    CHECK(sdk_rank_swap(all, SOURCES, PLACES, now) <= SDK_RANK_SWAPS);
    unseat_asked(all, SOURCES, now);
    CHECK(seat_all(all, SOURCES, PLACES, now) == PLACES);
  }

  CHECK(ranks[SLOW].seated && ranks[SLOW + 1].seated);

  /* Everybody was tried and nobody that waits is much faster, so all stay */
  CHECK(sdk_rank_swap(all, SOURCES, PLACES, now) == 0u);

  /* A source is judged again once its speed is forgotten */
  now += SDK_RANK_KEPT_MS;

  uint32_t slow = 0u;

  while (!ranks[slow].seated) {
    ++slow;
  }

  sdk_rank_gave(&ranks[SLOW], 50000000u);
  sdk_rank_gave(&ranks[SLOW + 1], 50000000u);
  CHECK(sdk_rank_swap(all, SOURCES, PLACES, now) == SDK_RANK_SWAPS);
  CHECK(!ranks[SLOW].leaves && !ranks[SLOW + 1].leaves);

  /* One that is needed stays, and is not asked again at once */
  uint32_t asked = 0u;

  while (!ranks[asked].leaves) {
    ++asked;
  }

  sdk_rank_stay(&ranks[asked], now);
  (void)sdk_rank_swap(all, SOURCES, PLACES, now + 1u);
  CHECK(!ranks[asked].leaves && ranks[asked].seated);
}

/* A slower source that left lowers what is expected of the untried ones, which still get their turn */
static void test_rank_untried(void) {
  enum { SOURCES = 3 };

  sdk_rank ranks[SOURCES];
  sdk_candidate all[SOURCES];

  memset(ranks, 0, sizeof(ranks));

  for (uint32_t i = 0u; i < SOURCES; ++i) {
    all[i] = (sdk_candidate) { &ranks[i], i != 1u, 0 };
  }

  for (uint32_t i = 0u; i < 2u; ++i) {
    sdk_rank_seat(&ranks[i], 1000u);
    sdk_rank_gave(&ranks[i], 30000u + i * 10000u);
    sdk_rank_gave(&ranks[i], 30000u + i * 10000u);
  }

  sdk_rank_leave(&ranks[0], 1000u + SDK_RANK_LOOK_MS);
  CHECK(sdk_rank_next(all, SOURCES, 1000u + SDK_RANK_LOOK_MS) == 2u);
  CHECK(sdk_rank_swap(all, SOURCES, 1u, 1000u + SDK_RANK_LOOK_MS) == 1u && ranks[1].leaves);
}

/* Addresses where nobody answers never hold more than a few places while others work */
static void test_rank_dead(void) {
  enum { SOURCES = 40, PLACES = 8 };

  sdk_rank ranks[SOURCES];
  sdk_candidate all[SOURCES];
  uint64_t now = 1000u;

  memset(ranks, 0, sizeof(ranks));

  for (uint32_t i = 0u; i < SOURCES; ++i) {
    all[i] = (sdk_candidate) { &ranks[i], 1, 0 };
  }

  (void)seat_all(all, SOURCES, PLACES, now);

  for (uint32_t second = 0u; second < 120u; ++second) {
    uint32_t working = 0u;

    now += 1000u;

    for (uint32_t i = 0u; i < SOURCES; ++i) {
      if (ranks[i].seated && i < PLACES) {
        sdk_rank_gave(&ranks[i], 65536u);
        ++working;
      } else if (ranks[i].seated && now - ranks[i].seated_at >= 5000u) {
        sdk_rank_leave(&ranks[i], now); /* It gave up, and may be tried again */
        all[i].waits = 1;
        all[i].failed = 1;
      }
    }

    CHECK(working >= PLACES - SDK_RANK_SWAPS);
    (void)sdk_rank_swap(all, SOURCES, PLACES, now);
    unseat_asked(all, SOURCES, now);
    (void)seat_all(all, SOURCES, PLACES, now);
  }

  for (uint32_t i = 0u; i < PLACES; ++i) {
    CHECK(ranks[i].seated); /* Every address was tried once, and those that work have their places back */
  }
}

static int source_at(sdk_object *o, uint32_t slot, sdk_peer *out) {
  pthread_mutex_lock(&o->lock);

  int found = slot < o->peer_count;

  if (found) {
    *out = o->peers[slot];
  }

  pthread_mutex_unlock(&o->lock);

  return found;
}

static void ask_to_leave(sdk_object *o, uint32_t slot) {
  pthread_mutex_lock(&o->lock);
  o->peers[slot].rank.leaves = 1;
  pthread_mutex_unlock(&o->lock);
}

/* A source that is asked to make room does so unless it alone has what is missing */
static void test_make_room(void) {
  char seed_id[PUDN_SDK_ID_BYTES], other_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  char address[32];
  pudn_session *a = start("room-a", 300000u, NULL);
  pudn_session *b = start("room-b", 300000u, NULL);
  char *link = share(a, "folder", seed_id);
  char *link_b = share(b, "folder", other_id);
  pudn_session *c = start("room-c", 0u, NULL);

  CHECK(pudn_session_add_link(c, link, NULL, id) == PUDN_SDK_OK);

  while (info_of(c, id).done_blocks == 0u) {
    usleep(5000);
  }

  sdk_object *o = sdk_object_find(c, id);
  sdk_peer before, after;

  CHECK(source_at(o, 0u, &before) && before.active);
  ask_to_leave(o, 0u);

  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  do {
    usleep(5000);
    CHECK(source_at(o, 0u, &after));
  } while (after.rank.leaves && sdk_now_ms() < deadline);

  CHECK(after.active && after.rank.seated_at == before.rank.seated_at && after.rank.stays_until > 0u);

  /* Now another one has everything too */
  uint32_t had = info_of(c, id).done_blocks;

  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)pudn_session_peer_port(b));
  CHECK(pudn_session_add_peer(c, id, address) == PUDN_SDK_OK);
  deadline = sdk_now_ms() + WAIT_MS;

  while ((!source_at(o, 1u, &after) || after.gave_at == 0u) && sdk_now_ms() < deadline) {
    usleep(5000);
  }

  ask_to_leave(o, 0u);

  do {
    usleep(1000);
    CHECK(source_at(o, 0u, &after));
  } while (after.active && after.rank.seated_at == before.rank.seated_at && sdk_now_ms() < deadline);

  CHECK(!after.active || after.rank.seated_at != before.rank.seated_at);
  CHECK(after.failures == 0u && !after.banned && info_of(c, id).done_blocks >= had);
  sdk_object_release(o);
  pudn_session_set_limits(a, 0u, 0u);
  pudn_session_set_limits(b, 0u, 0u);
  (void)wait_state(c, id, PUDN_STATE_SEEDING);
  expect_same(c, id, "folder/deep/big.bin", "deep/big.bin");
  free(link);
  free(link_b);
  pudn_session_close(c);
  pudn_session_close(b);
  pudn_session_close(a);
}

/* More slow sources than connections, and one fast source that is heard of last */
static void test_crowded_out(void) {
  enum { SLOW = SDK_MAX_WORKERS + 2 };

  pudn_session *slow[SLOW];
  char ids[SLOW][PUDN_SDK_ID_BYTES], fast_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  char address[32];
  char *link = NULL;

  for (uint32_t i = 0u; i < SLOW; ++i) {
    char name[32];

    snprintf(name, sizeof(name), "crowd-%u", (unsigned)i);
    slow[i] = start(name, 40000u, NULL);

    char *own = share(slow[i], "folder", ids[i]);

    link = link != NULL ? link : own;

    if (link != own) {
      free(own);
    }
  }

  pudn_session *fast = start("crowd-fast", 0u, NULL);

  free(share(fast, "folder", fast_id));

  pudn_session *c = start("crowd-c", 0u, NULL);

  CHECK(pudn_session_add_link(c, link, NULL, id) == PUDN_SDK_OK);

  for (uint32_t i = 1u; i <= SLOW; ++i) {
    snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)pudn_session_peer_port(i < SLOW ? slow[i] : fast));
    CHECK(pudn_session_add_peer(c, id, address) == PUDN_SDK_OK);
  }

  pudn_object_info info = wait_state(c, id, PUDN_STATE_SEEDING);

  CHECK(info_of(fast, fast_id).uploaded_bytes > info.total_bytes / 4u);
  expect_same(c, id, "folder/deep/big.bin", "deep/big.bin");
  free(link);
  pudn_session_close(c);
  pudn_session_close(fast);

  for (uint32_t i = 0u; i < SLOW; ++i) {
    pudn_session_close(slow[i]);
  }
}

/* b takes only one file and stays partial; c then gets that file from b alone */
static void test_selection_and_swarm(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], third[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("sa", 400000u, NULL);
  char *link = share(a, "folder", seed_id);
  pudn_session *b = start("sb", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);

  while (info_of(b, id).block_count == 0u) {
    usleep(10000);
  }

  uint32_t second = 1u; /* deep/big.bin sorts first */
  uint32_t outside = 9u;

  CHECK(pudn_session_select(b, id, &outside, 1u) == PUDN_SDK_ERR_ARG);
  CHECK(pudn_session_select(b, id, &second, 1u) == PUDN_SDK_OK);
  pudn_session_set_limits(a, 0u, 0u);

  pudn_object_info info = wait_state(b, id, PUDN_STATE_PARTIAL);

  CHECK(info.done_blocks < info.block_count);

  /* A partial peer is a source for others */
  char *link_b = NULL;

  CHECK(pudn_session_share_link(b, id, &link_b) == PUDN_SDK_OK);
  CHECK(pudn_session_pause(a, seed_id) == PUDN_SDK_OK);

  pudn_session *c = start("sc", 0u, NULL);

  CHECK(pudn_session_add_link(c, link_b, NULL, third) == PUDN_SDK_OK);

  uint8_t *data = (uint8_t *)malloc(SMALL_BYTES);
  uint8_t *want = (uint8_t *)malloc(SMALL_BYTES);
  char *path = at("folder/small.mp4");
  FILE *fp = fopen(path, "rb");

  CHECK(data != NULL && want != NULL && fp != NULL && fread(want, 1u, SMALL_BYTES, fp) == SMALL_BYTES);
  fclose(fp);
  free(path);

  while (info_of(c, third).block_count == 0u) {
    usleep(10000);
  }

  CHECK(pudn_session_read(c, third, BIG_BYTES, SMALL_BYTES, data) == PUDN_SDK_OK);
  CHECK(memcmp(data, want, SMALL_BYTES) == 0);

  /* Reading an unselected file asks for it, and selecting all completes */
  CHECK(pudn_session_resume(a, seed_id) == PUDN_SDK_OK);
  CHECK(pudn_session_read(b, id, 1000u, 5000u, data) == PUDN_SDK_OK);
  CHECK(pudn_session_select(b, id, NULL, 0u) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  (void)wait_state(c, third, PUDN_STATE_SEEDING);
  expect_same(c, third, "folder/deep/big.bin", "deep/big.bin");
  free(data);
  free(want);
  free(link);
  free(link_b);
  pudn_session_close(c);
  pudn_session_close(b);
  pudn_session_close(a);
}

static void test_gateway(void) {
  static char reply[2u * SMALL_BYTES];
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], auth[256], path[512];
  pudn_session *a = start("ga", 300000u, NULL);
  char *link = share(a, "folder", seed_id);
  pudn_session *b = start("gb", 0u, NULL);

  snprintf(auth, sizeof(auth), "Authorization: Bearer %s\r\n", pudn_session_token(b));
  CHECK(http(b, "GET", "/v1/objects", "", "", reply, sizeof(reply)) == 401);
  CHECK(http(b, "GET", "/v1/objects", "Authorization: Bearer 0\r\n", "", reply, sizeof(reply)) == 401);
  CHECK(http(b, "GET", "/v1/objects", "Host: evil.example\r\n", "", reply, sizeof(reply)) == 403);
  CHECK(http(b, "GET", "/v1/status", auth, "", reply, sizeof(reply)) == 200);
  CHECK(http(b, "PUT", "/v1/status", auth, "", reply, sizeof(reply)) == 405);
  CHECK(http(b, "POST", "/v1/objects", auth, "{\"link\":\"pudn://v1/nope\"}", reply, sizeof(reply)) == 400);
  CHECK(http(b, "POST", "/v1/objects", auth, "{\"path\":\"relative\"}", reply, sizeof(reply)) == 400);
  CHECK(http(b, "POST", "/v1/objects", auth, "[", reply, sizeof(reply)) == 400);
  snprintf(path, sizeof(path), "{\"link\":\"%s\"}", link);
  CHECK(http(b, "POST", "/v1/objects", auth, path, reply, sizeof(reply)) == 201);

  const char *found = strstr(reply, "\"id\":\"");

  CHECK(found != NULL);
  memcpy(id, found + 6, sizeof(id) - 1u);
  id[sizeof(id) - 1u] = '\0';

  while (info_of(b, id).block_count == 0u) {
    usleep(10000);
  }

  /* The end of the last file plays long before the download could finish */
  char *url = NULL;

  CHECK(pudn_session_stream_url(b, id, "missing", &url) == PUDN_SDK_ERR_ARG);
  CHECK(pudn_session_stream_url(b, id, "small.mp4", &url) == PUDN_SDK_OK);

  char *local = strstr(url, "/stream/");

  CHECK(local != NULL);
  CHECK(http(b, "GET", local, "Range: bytes=-1000\r\n", "", reply, sizeof(reply)) == 206);
  CHECK(strstr(reply, "Content-Range: bytes 699000-699999/700000") != NULL);

  pudn_object_info info = info_of(b, id);

  CHECK(info.done_blocks < info.block_count);
  CHECK(http(b, "POST", local, "", "", reply, sizeof(reply)) == 405);
  local[10] = local[10] == '0' ? '1' : '0';
  CHECK(http(b, "GET", local, "", "", reply, sizeof(reply)) == 401);
  snprintf(path, sizeof(path), "/v1/objects/%s/files", id);
  CHECK(http(b, "GET", path, auth, "", reply, sizeof(reply)) == 200 && strstr(reply, "deep/big.bin") != NULL);
  snprintf(path, sizeof(path), "/v1/objects/%s", id);
  CHECK(http(b, "DELETE", path, auth, "", reply, sizeof(reply)) == 200);
  CHECK(http(b, "GET", path, auth, "", reply, sizeof(reply)) == 404);
  CHECK(!pudn_session_stop_requested(b));
  CHECK(http(b, "POST", "/v1/shutdown", auth, "{}", reply, sizeof(reply)) == 200 && pudn_session_stop_requested(b));
  free(url);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
}

/* The seeder is reachable only through the relay */
static pudn_session *start_found(const char *name, const char *relay, const char *entries) {
  char state[64], downloads[64];

  snprintf(state, sizeof(state), "%s-state", name);
  snprintf(downloads, sizeof(downloads), "%s-downloads", name);

  char *state_path = at(state);
  char *download_path = at(downloads);
  pudn_session *s = NULL;
  pudn_session_options options = { state_path, download_path, 0u, 0u, 0, 1, NULL, relay, 0u, 0u, entries };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);
  free(state_path);
  free(download_path);

  return s;
}

/* Leaves only what identifies the content */
static void drop_hints(char *link) {
  char *peer = strstr(link, "&peer=");
  char *relay = strstr(link, "&relay=");
  char *cut = peer != NULL && (relay == NULL || peer < relay) ? peer : relay;

  if (cut != NULL) {
    *cut = '\0';
  }
}

static int knows(pudn_session *s, const char *id, peer_kind kind) {
  sdk_object *o = sdk_object_find(s, id);
  int known = 0;

  CHECK(o != NULL);
  pthread_mutex_lock(&o->lock);

  for (uint32_t i = 0u; i < o->peer_count; ++i) {
    known |= o->peers[i].kind == kind;
  }

  pthread_mutex_unlock(&o->lock);
  sdk_object_release(o);

  return known;
}

/* A link without a single address is enough once both sides know one entry */
static void test_directory(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  pudn_relay *relay = NULL;
  pudn_network_info net;

  CHECK(pudn_relay_open(0u, PUDN_REACH_THIS_MACHINE, NULL, &relay) == PUDN_SDK_OK);
  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)pudn_relay_port(relay));

  pudn_session *a = start_found("da", address, address);
  char *link = share(a, "folder", seed_id);

  drop_hints(link);

  pudn_session *b = start_found("db", NULL, address);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
  CHECK(knows(b, id, PEER_DIRECT));
  CHECK(pudn_session_network(b, &net) == PUDN_SDK_OK && net.directory_on && net.directory_nodes >= 1u && !net.router_open);

  char *status = NULL;

  CHECK(pudn_session_status_json(b, &status) == PUDN_SDK_OK && strstr(status, "\"network\":{\"directory\":true") != NULL);
  pudn_sdk_free(status);
  pudn_session_close(b);

  /* Next time the nodes met before are enough, and the relay is found as well */
  b = start_found("db", NULL, NULL);
  CHECK(pudn_session_remove(b, id, 1) == PUDN_SDK_OK);
  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);

  char *other = share(a, "mutable.bin", seed_id);

  drop_hints(other);
  CHECK(pudn_session_add_link(b, other, NULL, id) == PUDN_SDK_OK);

  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (!knows(b, id, PEER_RELAY) && sdk_now_ms() < deadline) {
    (void)pudn_session_pause(b, id);

    sdk_object *o = sdk_object_find(b, id);

    pthread_mutex_lock(&o->lock);
    o->look_at = 0u;
    pthread_mutex_unlock(&o->lock);
    sdk_object_release(o);
    (void)pudn_session_resume(b, id);
    usleep(300000);
  }

  CHECK(knows(b, id, PEER_RELAY));

  /* A quiet session neither lists itself nor looks */
  pudn_session *quiet = start("dq", 0u, NULL);

  CHECK(pudn_session_network(quiet, &net) == PUDN_SDK_OK && !net.directory_on);
  pudn_session_close(quiet);
  free(other);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  pudn_relay_close(relay);
}

#define CROWD 40u

typedef struct {
  _Atomic int wanted;
  _Atomic int found;
  int offer;
  uint8_t key[32];
  char address[PUDN_NET_ENDPOINT_BYTES];
} member;

static int member_next(void *user, uint64_t now, directory_task *task) {
  member *m = (member *)user;

  (void)now;

  if (!atomic_exchange(&m->wanted, 0)) {
    return 0;
  }

  memcpy(task->key, m->key, 32u);
  task->offer = m->offer;
  task->port = 4242u;

  return 1;
}

static void member_found(void *user, const uint8_t key[32], provider_kind kind, const char *address) {
  member *m = (member *)user;

  if (memcmp(key, m->key, 32u) == 0 && kind == PROVIDER_PEER && !atomic_load(&m->found)) {
    snprintf(m->address, sizeof(m->address), "%s", address);
    atomic_store(&m->found, 1);
  }
}

static uint16_t free_port(void) {
  uint16_t port = 0u;
  int32_t fd = pudn_peer_listen(0u, &port);

  CHECK(fd >= 0);
  close(fd);

  return port;
}

/* A number free for TCP may be taken for UDP, so a taken one is only a reason to try the next */
static uint16_t open_node(const directory_host *host, sdk_directory **out) {
  uint16_t port = 0u;
  int32_t rc = PUDN_SDK_ERR_NET;

  for (int tries = 0; tries < 20 && rc == PUDN_SDK_ERR_NET; ++tries) {
    port = free_port();
    rc = sdk_directory_open(port, 1, host, out);
  }

  CHECK(rc == PUDN_SDK_OK);

  return port;
}

static void wait_nodes(sdk_directory *d, uint32_t least) {
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (sdk_directory_nodes(d) < least && sdk_now_ms() < deadline) {
    usleep(20000);
  }

  CHECK(sdk_directory_nodes(d) >= least);
}

/* Each node knows only the one before it, and the ends still find each other */
static void test_directory_crowd(void) {
  static member members[CROWD];
  sdk_directory *nodes[CROWD];
  char last[64] = "";

  memset(members, 0, sizeof(members));

  for (uint32_t i = 0u; i < CROWD; ++i) {
    const directory_host host = { &members[i], member_next, member_found };

    memset(members[i].key, 0xA7, 32u);

    uint16_t port = open_node(&host, &nodes[i]);

    sdk_directory_contacts(nodes[i], last, 1);
    snprintf(last, sizeof(last), "127.0.0.1:%u", (unsigned)port);
  }

  for (uint32_t i = 0u; i < CROWD; ++i) {
    wait_nodes(nodes[i], 1u);
  }

  sleep(3);
  members[0].offer = 1;
  atomic_store(&members[0].wanted, 1);

  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (!atomic_load(&members[CROWD - 1u].found) && sdk_now_ms() < deadline) {
    usleep(500000);
    atomic_store(&members[CROWD - 1u].wanted, 1);
  }

  CHECK(atomic_load(&members[CROWD - 1u].found));
  CHECK(strcmp(members[CROWD - 1u].address, "127.0.0.1:4242") == 0);

  /* Half of them vanish without a word */
  for (uint32_t i = 1u; i < CROWD - 1u; i += 2u) {
    sdk_directory_close(nodes[i]);
    nodes[i] = NULL;
  }

  atomic_store(&members[0].wanted, 1);
  sleep(6);

  uint32_t seeker = CROWD - 2u;

  deadline = sdk_now_ms() + WAIT_MS;

  while (!atomic_load(&members[seeker].found) && sdk_now_ms() < deadline) {
    atomic_store(&members[seeker].wanted, 1);
    usleep(500000);
  }

  CHECK(atomic_load(&members[seeker].found));

  for (uint32_t i = 0u; i < CROWD; ++i) {
    sdk_directory_close(nodes[i]);
  }
}

typedef struct {
  int fd;
  struct sockaddr_in to;
  uint8_t key[32];
} stranger;

static ssize_t tell(stranger *x, const uint8_t *out, size_t len, uint8_t *in, size_t cap) {
  struct timeval tv = { 0, 400000 };

  (void)setsockopt(x->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)sendto(x->fd, out, len, 0, (const struct sockaddr *)&x->to, sizeof(x->to));

  for (;;) {
    ssize_t n = recv(x->fd, in, cap, 0);

    if (n <= 0 || in[4] == 'R') { /* It also asks who we are */
      return n;
    }
  }
}

static void find_packet(const stranger *x, uint8_t out[800]) {
  memset(out, 0, 800u);
  memcpy(out, "PDR1F", 5u);
  memset(out + 5, 0x11, 8u);
  memset(out + 13, 0x22, 32u);
  memcpy(out + 45, x->key, 32u);
}

/* Speaks to a node byte by byte: nothing forged is kept and nothing crashes */
static void test_directory_hostile(void) {
  member me;
  sdk_directory *d = NULL;
  uint8_t find[800], announce[88], in[2048];
  stranger x;

  memset(&me, 0, sizeof(me));
  memset(&x, 0, sizeof(x));

  const directory_host host = { &me, member_next, member_found };
  uint16_t port = open_node(&host, &d);
  sdk_directory *second = NULL;

  CHECK(sdk_directory_open(port, 1, &host, &second) == PUDN_SDK_ERR_NET && second == NULL);
  x.fd = socket(AF_INET, SOCK_DGRAM, 0);
  x.to.sin_family = AF_INET;
  x.to.sin_port = htons(port);
  x.to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  memset(x.key, 0x5A, 32u);

  find_packet(&x, find);

  ssize_t n = tell(&x, find, sizeof(find), in, sizeof(in));

  CHECK(n == 45 + 18 + 8 + 1 + 1 && in[71] == 0u && in[72] == 0u);
  CHECK(tell(&x, find, 77u, in, sizeof(in)) <= 0); /* A short question gets no larger answer */

  memset(announce, 0, sizeof(announce));
  memcpy(announce, "PDR1A", 5u);
  memset(announce + 13, 0x22, 32u);
  memcpy(announce + 45, x.key, 32u);
  announce[87] = 99u;
  CHECK(tell(&x, announce, sizeof(announce), in, sizeof(in)) <= 0);
  n = tell(&x, find, sizeof(find), in, sizeof(in));
  CHECK(n > 72 && in[71] == 0u); /* Without the token it was not kept */
  memcpy(announce + 77, in + 63, 8u);
  CHECK(tell(&x, announce, sizeof(announce), in, sizeof(in)) <= 0);
  n = tell(&x, find, sizeof(find), in, sizeof(in));
  CHECK(n > 72 && in[71] == 1u && in[72 + 1 + 12] == 127u && in[72 + 18] == 99u);

  /* One host cannot fill a key */
  for (uint32_t i = 1u; i < 150u; ++i) {
    announce[86] = (uint8_t)(i >> 8);
    announce[87] = (uint8_t)i;
    (void)sendto(x.fd, announce, sizeof(announce), 0, (const struct sockaddr *)&x.to, sizeof(x.to));
  }

  usleep(1200000);
  n = tell(&x, find, sizeof(find), in, sizeof(in));
  CHECK(n > 0 && n <= 800 && in[71] == 16u);

  /* Unasked replies and noise of every kind and length */
  unsigned seed = 9u;

  for (uint32_t i = 0u; i < 20000u; ++i) {
    uint8_t noise[801];

    for (size_t k = 0u; k < sizeof(noise); ++k) {
      seed = seed * 1664525u + 1013904223u;
      noise[k] = (uint8_t)(seed >> 24);
    }

    memcpy(noise, "PDR1", 4u);
    noise[4] = (uint8_t)"FRA"[i % 3u];
    (void)sendto(x.fd, noise, i % 5u == 0u ? 800u : (seed >> 8) % sizeof(noise), 0, (const struct sockaddr *)&x.to, sizeof(x.to));

    if (i % 150u == 0u) {
      usleep(10000);
    }
  }

  sleep(2);

  while (recv(x.fd, in, sizeof(in), MSG_DONTWAIT) > 0) {
  }

  CHECK(tell(&x, find, sizeof(find), in, sizeof(in)) > 0);
  CHECK(sdk_directory_nodes(d) == 0u && !atomic_load(&me.found));
  close(x.fd);
  sdk_directory_close(d);
}

/* A home router that speaks one of the two protocols */
typedef struct {
  int udp;
  int tcp;
  uint16_t udp_port;
  uint16_t tcp_port;
  int small;                        /* Answers the binary protocol */
  _Atomic int stop;
  _Atomic int opened;
  _Atomic int closed;
} fake_router;

static void answer_web(fake_router *r) {
  char in[4096], out[2048], body[1024] = "";
  size_t got = 0u;
  ssize_t n = 0;
  int fd = accept(r->tcp, NULL, NULL);
  struct timeval tv = { 0, 200000 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  while (got + 1u < sizeof(in) && (n = recv(fd, in + got, sizeof(in) - 1u - got, 0)) > 0) {
    got += (size_t)n;
  }

  in[got] = '\0';

  if (strncmp(in, "GET /about.xml", 14u) == 0) {
    snprintf(body, sizeof(body), "<root><service><serviceType>urn:other</serviceType><controlURL>/no</controlURL></service><service>"
             "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/ctl</controlURL></service></root>");
  } else if (strstr(in, "#AddPortMapping") != NULL && strstr(in, "<NewInternalClient>127.0.0.1<") != NULL) {
    atomic_fetch_add(&r->opened, 1);
  } else if (strstr(in, "#DeletePortMapping") != NULL) {
    atomic_fetch_add(&r->closed, 1);
  }

  int len = snprintf(out, sizeof(out), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n%s", strlen(body), body);

  if (got > 0u) {
    (void)pudn_net_send_all(fd, out, (size_t)len);
  }

  close(fd);
}

static void *fake_router_main(void *arg) {
  fake_router *r = (fake_router *)arg;

  while (!atomic_load(&r->stop)) {
    struct pollfd fds[2] = { { r->udp, POLLIN, 0 }, { r->tcp, POLLIN, 0 } };
    uint8_t in[1024];
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);

    if (poll(fds, 2u, 50) <= 0) {
      continue;
    }

    if (fds[1].revents != 0) {
      answer_web(r);
    }

    if (fds[0].revents == 0) {
      continue;
    }

    ssize_t n = recvfrom(r->udp, in, sizeof(in), 0, (struct sockaddr *)&from, &from_len);

    if (r->small && n == 12) {
      uint8_t out[16] = { 0u, (uint8_t)(128u + in[1]), 0u, 0u, 0u, 0u, 0u, 1u, in[4], in[5], 0x9Cu, 0x40u, in[8], in[9], in[10], in[11] };
      int lease = in[8] | in[9] | in[10] | in[11];

      atomic_fetch_add(lease != 0 ? &r->opened : &r->closed, 1);
      (void)sendto(r->udp, out, sizeof(out), 0, (const struct sockaddr *)&from, from_len);
    } else if (!r->small && n > 8 && memcmp(in, "M-SEARCH", 8u) == 0) {
      char out[256];

      /* First a device that points somewhere else, which must be ignored */
      int len = snprintf(out, sizeof(out), "HTTP/1.1 200 OK\r\nLOCATION: http://192.0.2.1:80/about.xml\r\n\r\n");

      (void)sendto(r->udp, out, (size_t)len, 0, (const struct sockaddr *)&from, from_len);
      len = snprintf(out, sizeof(out), "HTTP/1.1 200 OK\r\nLocation: http://127.0.0.1:%u/about.xml\r\n\r\n", (unsigned)r->tcp_port);
      (void)sendto(r->udp, out, (size_t)len, 0, (const struct sockaddr *)&from, from_len);
    }
  }

  return NULL;
}

static void test_router(void) {
  for (int small = 0; small < 2; ++small) {
    fake_router r;
    pthread_t thread;
    char place[64];
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);

    memset(&r, 0, sizeof(r));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    r.small = small;
    r.udp = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(bind(r.udp, (const struct sockaddr *)&addr, sizeof(addr)) == 0 && getsockname(r.udp, (struct sockaddr *)&addr, &len) == 0);
    r.udp_port = ntohs(addr.sin_port);
    r.tcp = pudn_peer_listen(0u, &r.tcp_port);
    CHECK(r.tcp >= 0 && pthread_create(&thread, NULL, fake_router_main, &r) == 0);
    snprintf(place, sizeof(place), "127.0.0.1:%u", (unsigned)r.udp_port);

    const router_places places = { place, place };
    sdk_router *router = NULL;

    CHECK(sdk_router_open(47700u, &places, &router) == PUDN_SDK_OK);

    uint64_t deadline = sdk_now_ms() + WAIT_MS;

    while (sdk_router_port(router) == 0u && sdk_now_ms() < deadline) {
      usleep(20000);
    }

    CHECK(sdk_router_port(router) == (small ? 40000u : 47700u));
    CHECK(atomic_load(&r.opened) == 2 && atomic_load(&r.closed) == 0);
    sdk_router_close(router);
    CHECK(atomic_load(&r.closed) == 2); /* Nothing stays open behind us */
    atomic_store(&r.stop, 1);
    pthread_join(thread, NULL);
    close(r.udp);
    close(r.tcp);
  }
}

static void test_relay(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  pudn_relay *relay = NULL;

  CHECK(pudn_relay_open(0u, PUDN_REACH_THIS_MACHINE, NULL, &relay) == PUDN_SDK_OK);
  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)pudn_relay_port(relay));

  pudn_session *a = start("ra", 0u, address);
  char *link = share(a, "folder", seed_id);
  char *peer = strstr(link, "&peer=");
  char *hint = strstr(link, "&relay=");

  CHECK(peer != NULL && hint != NULL && hint > peer);
  memmove(peer, hint, strlen(hint) + 1u);

  pudn_session *b = start("rb", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  pudn_relay_close(relay);
}

typedef struct {
  int fd;
  _Atomic int served;
  int endless;
  int dripping;
  char root[65]; /* The object it claims to have */
} liar;

static int32_t liar_root(void *user, uint32_t index, char root_hex[65]) {
  memcpy(root_hex, ((const liar *)user)->root, 65u);

  return index == 0u;
}

static void *liar_main(void *arg);

static pthread_t liar_start(liar *l, const char *link) {
  pthread_t thread;
  const char *root = strstr(link, "root=");

  CHECK(root != NULL);
  snprintf(l->root, sizeof(l->root), "%.64s", root + 5);
  CHECK(pthread_create(&thread, NULL, liar_main, l) == 0);

  return thread;
}

/* A real encrypted answer, sent so slowly that no single read ever times out */
static void drip_block(pudn_secure_conn *conn, const uint8_t *data, size_t len) {
  int pair[2];
  uint8_t byte;
  int fd = conn->fd;

  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
    return; /* Not a check: this runs beside the thread that counts them */
  }

  int room = 65536;

  (void)setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &room, sizeof(room));
  (void)setsockopt(pair[1], SOL_SOCKET, SO_RCVBUF, &room, sizeof(room));
  pudn_net_no_sigpipe(fd);
  conn->fd = pair[0];

  int32_t rc = pudn_secure_send_frame(conn, PUDN_WIRE_BLOCK, data, len);

  conn->fd = fd;
  close(pair[0]);

  while (rc == PUDN_PLAYER_OK && read(pair[1], &byte, 1u) == 1 && pudn_net_send_all(fd, &byte, 1u) == PUDN_PLAYER_OK) {
    usleep(100000);
  }

  close(pair[1]);
}

/* Speaks the protocol correctly but sends made-up blocks */
static void *liar_main(void *arg) {
  liar *l = (liar *)arg;

  for (;;) {
    int fd = accept(l->fd, NULL, NULL);
    pudn_secure_conn conn;

    if (fd < 0) {
      return NULL;
    }

    uint8_t kind = 0u;
    uint8_t in[2048];
    static uint8_t junk[65536];
    size_t len = 0u;

    if (pudn_secure_handshake_server(fd, PUDN_CAP_AEAD, liar_root, l, &conn) == PUDN_PLAYER_OK) {
      while (pudn_secure_recv_frame(&conn, &kind, in, sizeof(in), &len) == PUDN_PLAYER_OK && kind != PUDN_WIRE_BYE) {
        static const uint8_t MORE = 1u;

        while (l->endless && kind == PUDN_WIRE_DESC && pudn_secure_send_frame(&conn, kind, &MORE, 1u) == PUDN_PLAYER_OK) {
          atomic_fetch_add(&l->served, 1);
        }

        if (l->dripping && kind == PUDN_WIRE_GETB) {
          atomic_fetch_add(&l->served, 1);
          drip_block(&conn, junk, 16384u);
          break;
        }

        size_t size = kind == PUDN_WIRE_GETB ? sizeof(junk) : 0u;

        atomic_fetch_add(&l->served, size > 0u ? 1 : 0);
        (void)pudn_secure_send_frame(&conn, kind == PUDN_WIRE_GETB ? PUDN_WIRE_BLOCK : kind, junk, size);
      }
    }

    close(fd);
  }
}

/* A descriptor that never ends must not keep the honest peer waiting */
static void test_endless_descriptor(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  uint16_t port = 0u;
  liar l;

  l.fd = pudn_peer_listen(0u, &port);
  l.endless = 1;
  l.dripping = 0;
  atomic_init(&l.served, 0);
  CHECK(l.fd >= 0);

  pudn_session *a = start("ia", 0u, NULL);
  char *link = share(a, "folder/small.mp4", seed_id);
  pthread_t thread = liar_start(&l, link);
  char *honest = strstr(link, "&peer=");

  CHECK(honest != NULL);
  *honest = '\0';
  honest += strlen("&peer=");
  honest[strcspn(honest, "&")] = '\0';

  pudn_session *b = start("ib", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)port);
  CHECK(pudn_session_add_peer(b, id, address) == PUDN_SDK_OK);

  for (int i = 0; i < 100 && atomic_load(&l.served) == 0; ++i) {
    usleep(50000);
  }

  CHECK(atomic_load(&l.served) > 0);
  CHECK(pudn_session_add_peer(b, id, honest) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  (void)shutdown(l.fd, SHUT_RDWR);
  close(l.fd);
  pthread_join(thread, NULL);
}

/* Blocks held by a peer that barely sends must be fetched from another */
static void test_dripping_peer(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  uint16_t port = 0u;
  liar l;

  l.fd = pudn_peer_listen(0u, &port);
  l.endless = 0;
  l.dripping = 1;
  atomic_init(&l.served, 0);
  CHECK(l.fd >= 0);

  pudn_session *a = start("da", 200000u, NULL);
  char *link = share(a, "folder/small.mp4", seed_id);
  pthread_t thread = liar_start(&l, link);
  pudn_session *b = start("db", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)port);
  CHECK(pudn_session_add_peer(b, id, address) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/small.mp4", "");
  CHECK(atomic_load(&l.served) > 0);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  (void)shutdown(l.fd, SHUT_RDWR);
  close(l.fd);
  pthread_join(thread, NULL);
}

static void test_hostile_peers_and_files(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  uint16_t port = 0u;
  liar l;

  l.fd = pudn_peer_listen(0u, &port);
  l.endless = 0;
  l.dripping = 0;
  atomic_init(&l.served, 0);
  CHECK(l.fd >= 0);

  pudn_session *a = start("ha", 1000000u, NULL);
  char *link = share(a, "mutable.bin", seed_id);
  pthread_t thread = liar_start(&l, link);
  pudn_session *b = start("hb", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)port);
  CHECK(pudn_session_add_peer(b, id, "no port") == PUDN_SDK_ERR_ARG);
  CHECK(pudn_session_add_peer(b, id, address) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "mutable.bin", "");

  int served = atomic_load(&l.served);

  CHECK(served > 0 && served <= 4); /* One window, then never again */

  /* A shared file that changes is refused, not served */
  uint8_t data[100];

  write_random("mutable.bin", SMALL_BYTES, 99u);
  CHECK(pudn_session_read(a, seed_id, 0u, sizeof(data), data) == PUDN_SDK_ERR_INTEGRITY);
  CHECK(wait_state(a, seed_id, PUDN_STATE_ERROR).error[0] != '\0');

  /* A damaged download repairs itself once somebody has the bytes */
  write_random("mutable.bin", SMALL_BYTES, 7u);
  CHECK(pudn_session_resume(a, seed_id) == PUDN_SDK_OK);
  (void)wait_state(a, seed_id, PUDN_STATE_SEEDING);

  char *path = NULL;

  CHECK(pudn_session_path(b, id, &path) == PUDN_SDK_OK);

  int fd = open(path, O_WRONLY);

  CHECK(fd >= 0 && pwrite(fd, "damage", 6u, 10) == 6 && close(fd) == 0);
  free(path);
  (void)pudn_session_read(b, id, 0u, sizeof(data), data);
  CHECK(pudn_session_read(b, id, 0u, sizeof(data), data) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "mutable.bin", "");
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  (void)shutdown(l.fd, SHUT_RDWR);
  close(l.fd);
  pthread_join(thread, NULL);
}

/* One request on an open session; returns how many bytes came back */
static size_t ask(pudn_secure_conn *conn, uint8_t kind, const char *key) {
  static uint8_t reply[PUDN_PLAYER_MAX_BLOCK_BYTES + 1u];
  uint8_t got_kind = 0u;
  size_t got = 0u;

  CHECK(pudn_secure_send_frame(conn, kind, (const uint8_t *)key, strlen(key)) == PUDN_PLAYER_OK);
  CHECK(pudn_secure_recv_frame(conn, &got_kind, reply, sizeof(reply), &got) == PUDN_PLAYER_OK);
  CHECK(got_kind == (kind == PUDN_WIRE_GETB ? PUDN_WIRE_BLOCK : kind));

  return kind == PUDN_WIRE_HAVE ? (size_t)(got == 1u && reply[0] == 1u) : got;
}

/* A link to one object opens nothing else the same session shares */
static void test_one_link_one_object(void) {
  char id[2][PUDN_SDK_ID_BYTES], root[2][65], block[2][65], address[PUDN_NET_ENDPOINT_BYTES];
  static const char *const LEAVES[2] = { "folder/small.mp4", "mutable.bin" };
  pudn_session *a = start("la", 0u, NULL);

  for (int i = 0; i < 2; ++i) {
    free(share(a, LEAVES[i], id[i]));

    sdk_object *o = sdk_object_find(a, id[i]);

    CHECK(o != NULL);
    memcpy(root[i], o->desc->merkle_root, 65u);
    memcpy(block[i], o->desc->digests[0], 65u);
    snprintf(address, sizeof(address), "127.0.0.1:%d", 41001 + i);
    sdk_object_add_peer(o, address, PEER_DIRECT);
    sdk_object_release(o);
  }

  static const uint8_t KINDS[] = { PUDN_WIRE_DESC, PUDN_WIRE_MAP, PUDN_WIRE_PEX, PUDN_WIRE_HAVE, PUDN_WIRE_GETB };
  pudn_secure_conn conn;
  int fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, pudn_session_peer_port(a), 2000);

  CHECK(fd >= 0 && pudn_secure_handshake_client(fd, PUDN_CAP_AEAD | PUDN_CAP_MAP, root[0], &conn) == PUDN_PLAYER_OK);
  CHECK(strcmp(conn.root_hex, root[0]) == 0);

  for (int round = 0; round < 2; ++round) { /* Again once the session has an object in focus */
    for (size_t k = 0u; k < sizeof(KINDS); ++k) {
      int by_block = KINDS[k] == PUDN_WIRE_HAVE || KINDS[k] == PUDN_WIRE_GETB;

      CHECK(ask(&conn, KINDS[k], by_block ? block[0] : root[0]) > 0u);

      if (KINDS[k] != PUDN_WIRE_PEX) {
        CHECK(ask(&conn, KINDS[k], by_block ? block[1] : root[1]) == 0u);
      }
    }
  }

  /* While paused, the link still opens a session, and the session tells nothing */
  CHECK(pudn_session_pause(a, id[0]) == PUDN_SDK_OK);

  for (size_t k = 0u; k < sizeof(KINDS); ++k) {
    CHECK(ask(&conn, KINDS[k], KINDS[k] == PUDN_WIRE_HAVE || KINDS[k] == PUDN_WIRE_GETB ? block[0] : root[0]) == 0u);
  }

  CHECK(ask(&conn, PUDN_WIRE_PEX, "") == 0u);
  close(fd);
  pudn_session_close(a);
}

static void test_edges(void) {
  char id[PUDN_SDK_ID_BYTES], other[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("ea", 0u, NULL);
  char *link = share(a, "empty.txt", id);
  char *json = NULL;
  pudn_session *b = start("eb", 0u, NULL);

  CHECK(pudn_session_descriptor(a, id, &json) == PUDN_SDK_OK);
  CHECK(pudn_session_add_descriptor(b, json, strlen(json), NULL, other) == PUDN_SDK_OK);
  (void)wait_state(b, other, PUDN_STATE_SEEDING);
  expect_same(b, other, "empty.txt", "");

  char *root = strstr(json, "merkleRoot");

  CHECK(root != NULL);
  root[20] = root[20] == '0' ? '1' : '0';
  CHECK(pudn_session_add_descriptor(b, json, strlen(json), NULL, other) == PUDN_SDK_ERR_ARG);

  char *missing = at("missing");

  CHECK(pudn_session_add_path(a, missing, NULL, id) == PUDN_SDK_ERR_IO);
  CHECK(pudn_session_pause(a, "0123456789abcdef") == PUDN_SDK_ERR_NOT_FOUND);
  free(missing);
  free(json);
  free(link);

  /* A link nobody answers waits, and can still be closed or removed at once */
  CHECK(pudn_session_add_link(b, "pudn://v1/pudn:obj:v1:sha256-v1:"
                                 "00000000000000000000000000000000000000000000000000000000000000aa"
                                 "?root=00000000000000000000000000000000000000000000000000000000000000aa&peer=127.0.0.1:1",
                              NULL, other) == PUDN_SDK_OK);
  (void)wait_state(b, other, PUDN_STATE_RESOLVING);
  CHECK(pudn_session_remove(b, other, 1) == PUDN_SDK_OK);
  pudn_session_close(b);
  pudn_session_close(a);
}

static int was_dropped(int fd) {
  char byte;

  return recv(fd, &byte, 1u, MSG_DONTWAIT) == 0;
}

/* One address cannot take every place, and whoever is served keeps its own */
static void test_gate(void) {
  static const uint8_t FROM_CROWD[16] = { 4u, 9u };
  static const uint8_t FROM_ELSEWHERE[16] = { 4u, 8u };
  static int lines[SDK_MAX_INBOUND + 1u][2];
  sdk_pass passes[SDK_MAX_INBOUND + 1u];
  sdk_gate gate;

  sdk_gate_init(&gate);

  for (uint32_t i = 0u; i <= SDK_MAX_INBOUND; ++i) {
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, lines[i]) == 0);
  }

  /* The first is served, the second comes from elsewhere, and the crowd takes the rest */
  passes[0] = sdk_gate_enter(&gate, lines[0][0], FROM_CROWD, 100u);
  sdk_gate_asked(&gate, passes[0], 100u);
  passes[1] = sdk_gate_enter(&gate, lines[1][0], FROM_ELSEWHERE, 101u);

  for (uint32_t i = 2u; i < SDK_MAX_INBOUND; ++i) {
    passes[i] = sdk_gate_enter(&gate, lines[i][0], FROM_CROWD, 100u + i);
    CHECK(passes[i] != 0u);
  }

  passes[SDK_MAX_INBOUND] = sdk_gate_enter(&gate, lines[SDK_MAX_INBOUND][0], FROM_ELSEWHERE, 500u);
  CHECK(passes[SDK_MAX_INBOUND] != 0u);
  CHECK(was_dropped(lines[2][1]) && !was_dropped(lines[0][1]) && !was_dropped(lines[1][1]) && !was_dropped(lines[3][1]));

  /* The one who had to go cannot take the place of its follower with it */
  sdk_gate_leave(&gate, passes[2]);
  CHECK(sdk_gate_line(&gate, passes[SDK_MAX_INBOUND], lines[SDK_MAX_INBOUND][0]) == 1);
  CHECK(sdk_gate_line(&gate, passes[2], lines[2][0]) == 0);

  /* With everybody served nobody has to go, until somebody was silent for long */
  for (uint32_t i = 1u; i <= SDK_MAX_INBOUND; ++i) {
    sdk_gate_asked(&gate, passes[i], 1000u + i);
  }

  CHECK(sdk_gate_enter(&gate, lines[2][0], FROM_ELSEWHERE, 2000u) == 0u);
  sdk_gate_asked(&gate, passes[0], 9000u);

  sdk_pass late = sdk_gate_enter(&gate, lines[2][0], FROM_ELSEWHERE, 2000u + SDK_GATE_IDLE_MS);

  CHECK(late != 0u && was_dropped(lines[1][1]) && !was_dropped(lines[0][1]));
  sdk_gate_destroy(&gate);

  for (uint32_t i = 0u; i <= SDK_MAX_INBOUND; ++i) {
    close(lines[i][0]);
    close(lines[i][1]);
  }
}

/* Asking again after an error tries again, and a crash leaves a download that goes on */
static void test_second_try(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], again[PUDN_SDK_ID_BYTES];
  pudn_session *a = start("ta", 300000u, NULL);
  char *link = share(a, "folder/small.mp4", seed_id);
  pudn_session *b = start("tb", 0u, NULL);
  char *folder = at("tb-downloads");

  CHECK(chmod(folder, 0500) == 0);
  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_ERROR);
  CHECK(chmod(folder, 0700) == 0);
  CHECK(pudn_session_add_link(b, link, NULL, again) == PUDN_SDK_OK && strcmp(id, again) == 0);

  while (info_of(b, id).done_blocks == 0u) {
    usleep(5000);
  }

  char *state = at("tb-state/session.json");
  char text[8192];
  FILE *fp = fopen(state, "rb");

  CHECK(fp != NULL);
  text[fread(text, 1u, sizeof(text) - 1u, fp)] = '\0';
  CHECK(fclose(fp) == 0 && strstr(text, ".pudnpart") != NULL);
  pudn_session_set_limits(a, 0u, 0u);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/small.mp4", "");
  free(state);
  free(folder);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
}

static pudn_session *start_flat(const char *name) {
  char leaf[64];
  pudn_session *s = NULL;

  snprintf(leaf, sizeof(leaf), "%s-state", name);

  char *state = at(leaf);

  snprintf(leaf, sizeof(leaf), "%s-downloads", name);

  char *downloads = at(leaf);

  CHECK(pudn_session_open_flat(state, downloads, 65536, 0, PUDN_REACH_THIS_MACHINE, "", "", "", &s) == PUDN_SDK_ERR_ARG && s == NULL);
  CHECK(pudn_session_open_flat(state, downloads, 0, -1, PUDN_REACH_THIS_MACHINE, "", "", "", &s) == PUDN_SDK_ERR_ARG && s == NULL);
  CHECK(pudn_session_open_flat(state, downloads, 0, 0, 3, "", "", "", &s) == PUDN_SDK_ERR_ARG && s == NULL);
  CHECK(pudn_session_open_flat(state, downloads, 0, 0, PUDN_REACH_THIS_MACHINE, "", "", "", &s) == PUDN_SDK_OK && s != NULL);
  free(state);
  free(downloads);

  return s;
}

/* The forms that take only scalars, text, and handles */
/* How a test web server behaves, chosen by name in the address */
typedef struct {
  const char *name;
  const char *before;               /* Sent ahead of the real answer */
  int ranges, chunked, close, lie, cut;
  int honest;                       /* A download from it alone must finish */
  int mute;                         /* Leaves one question without an answer */
  int slow;                         /* Milliseconds between two pieces of 8 KiB */
} web_manner;

static const web_manner MANNERS[] = {
  { "plain", "", 1, 0, 0, 0, 0, 1, 0, 0 },
  { "closing", "", 1, 0, 1, 0, 0, 1, 0, 0 },
  { "chunked", "", 1, 1, 0, 0, 0, 1, 0, 0 },
  { "interim", "HTTP/1.1 103 Early Hints\r\nLink: </x>\r\n\r\n", 1, 0, 0, 0, 0, 1, 0, 0 },
  { "lying", "", 1, 0, 0, 1, 0, 0, 0, 0 },
  { "cutting", "", 1, 0, 1, 0, 1, 0, 0, 0 },
  { "endless", "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 100 Continue\r\n\r\n", 1, 0, 0, 0, 0, 0, 0, 0 },
  { "whole", "", 0, 0, 0, 0, 0, 0, 0, 0 },
  { "mute", "", 1, 0, 0, 0, 0, 1, 1, 0 }
};

typedef struct {
  int fd;
  uint16_t port;
  pthread_t thread;
  _Atomic int asked;
} web_server;

/* The one that keeps a reader waiting is not in the round of all the others */
static const web_manner SLOW = { "slow", "", 1, 0, 0, 0, 0, 1, 0, 40 };
static _Atomic int g_mute_asked;

static void web_send_file(int fd, const web_manner *m, const char *path, int ranged, unsigned long long from, unsigned long long to) {
  char head[4096], size[32];
  char *full = sdk_join(g_root, path); /* Not at(): only the main thread counts checks */
  FILE *fp = full != NULL ? fopen(full, "rb") : NULL;

  free(full);

  if (fp == NULL) {
    static const char GONE[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";

    (void)pudn_net_send_all(fd, GONE, sizeof(GONE) - 1u);

    return;
  }

  (void)fseek(fp, 0, SEEK_END);
  unsigned long long total = (unsigned long long)ftell(fp);
  ranged = ranged && m->ranges;
  from = ranged ? from : 0u;
  to = ranged && to < total ? to : total;
  (void)fseek(fp, (long)from, SEEK_SET);
  unsigned long long left = to - from;
  snprintf(size, sizeof(size), "Content-Length: %llu", left);

  int len = snprintf(head, sizeof(head), "%sHTTP/1.1 %s\r\nPolicy: %03000d\r\n%s\r\n%s\r\n", m->before, ranged ? "206 Partial Content" : "200 OK", 0,
                     m->chunked ? "Transfer-Encoding: chunked" : size, m->close ? "Connection: close\r\n" : "");
  int32_t rc = pudn_net_send_all(fd, head, (size_t)len);
  char data[8192];
  size_t n = 0u;

  while (rc == PUDN_PLAYER_OK && left > 0u && (n = fread(data, 1u, left < sizeof(data) ? (size_t)left : sizeof(data), fp)) > 0u) {
    if (m->lie && left > 4096u) {
      memset(data, 0, n);
    }

    if (m->slow > 0) {
      usleep((useconds_t)m->slow * 1000u);
    }

    if (m->cut && to - from - left > 20000u) {
      break;
    }

    len = snprintf(size, sizeof(size), "%zx\r\n", n);
    rc = m->chunked ? pudn_net_send_all(fd, size, (size_t)len) : rc;
    rc = rc == PUDN_PLAYER_OK ? pudn_net_send_all(fd, data, n) : rc;
    rc = rc == PUDN_PLAYER_OK && m->chunked ? pudn_net_send_all(fd, "\r\n", 2u) : rc;
    left -= n;
  }

  if (rc == PUDN_PLAYER_OK && m->chunked) {
    (void)pudn_net_send_all(fd, "0\r\nTrailer: x\r\n\r\n", 17u);
  }

  fclose(fp);
}

static void *web_serve(void *arg) {
  int fd = *(int *)arg;

  free(arg);

  for (;;) {
    char head[4096], path[1024], name[32];
    size_t len = 0u;

    while (len < 4u || memcmp(head + len - 4u, "\r\n\r\n", 4u) != 0) {
      if (len + 1u >= sizeof(head) || recv(fd, head + len, 1u, 0) != 1) {
        close(fd);

        return NULL;
      }

      ++len;
    }

    head[len] = '\0';
    unsigned long long from = 0u, to = 0u;

    const char *range = strstr(head, "Range: bytes=");
    int ranged = range != NULL && sscanf(range, "Range: bytes=%llu-%llu", &from, &to) == 2;
    const web_manner *m = NULL;
    int moved = sscanf(head, "GET /moved/%1023s", path) == 1;

    if (moved) {
      len = (size_t)snprintf(head, sizeof(head), "HTTP/1.1 302 Found\r\nLocation: /plain/%s\r\nContent-Length: 0\r\n\r\n", path);
      (void)pudn_net_send_all(fd, head, len);
    } else if (sscanf(head, "GET /%31[a-z]/%1023s", name, path) == 2) {
      for (size_t i = 0u; i < sizeof(MANNERS) / sizeof(MANNERS[0]); ++i) {
        m = strcmp(MANNERS[i].name, name) == 0 ? &MANNERS[i] : m;
      }

      m = strcmp(SLOW.name, name) == 0 ? &SLOW : m;
    }

    if (m != NULL && m->mute && ranged && atomic_fetch_add(&g_mute_asked, 1) == 1) {
      while (recv(fd, head, 1u, 0) > 0) {
      }

      close(fd);

      return NULL;
    }

    if (m != NULL) {
      web_send_file(fd, m, path, ranged, from, to + 1u);
    }

    if (!moved && (m == NULL || m->close)) {
      close(fd);

      return NULL;
    }
  }
}

static void *web_main(void *arg) {
  web_server *w = (web_server *)arg;

  for (;;) {
    int fd = accept(w->fd, NULL, NULL);

    if (fd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        continue; /* The listener has a wait of its own, which some systems apply here too */
      }

      return NULL;
    }

    atomic_fetch_add(&w->asked, 1);
    pudn_net_no_sigpipe(fd);

    pthread_t thread;
    int *own = (int *)malloc(sizeof(int));

    if (own == NULL) {
      close(fd);
      continue;
    }

    *own = fd;

    if (pthread_create(&thread, NULL, web_serve, own) == 0) {
      pthread_detach(thread);
    } else {
      free(own);
      close(fd);
    }
  }
}

static void web_start(web_server *w) {
  w->fd = pudn_peer_listen(0u, &w->port);
  atomic_init(&w->asked, 0);
  CHECK(w->fd >= 0 && pthread_create(&w->thread, NULL, web_main, w) == 0);
}

static void web_stop(web_server *w) {
  (void)shutdown(w->fd, SHUT_RDWR);
  close(w->fd);
  pthread_join(w->thread, NULL);
}

static void test_web_source(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[128], name[64];
  web_server w;

  web_start(&w);

  pudn_session *a = start("wa", 0u, NULL);
  char *link = share(a, "folder", seed_id);
  char *json = NULL;

  CHECK(pudn_session_descriptor(a, seed_id, &json) == PUDN_SDK_OK);

  char *path = at("folder.pudn");
  FILE *fp = fopen(path, "wb");

  CHECK(fp != NULL && fputs(json, fp) >= 0 && fclose(fp) == 0);
  free(path);
  free(json);

  char *peer = strstr(link, "&peer=");

  CHECK(peer != NULL);

  char *honest = sdk_strdup(peer + strlen("&peer="));

  honest[strcspn(honest, "&")] = '\0';
  *peer = '\0';

  for (size_t i = 0u; i <= sizeof(MANNERS) / sizeof(MANNERS[0]); ++i) {
    const web_manner *m = i < sizeof(MANNERS) / sizeof(MANNERS[0]) ? &MANNERS[i] : NULL;

    snprintf(name, sizeof(name), "w%zu", i);
    snprintf(address, sizeof(address), "http://127.0.0.1:%u/%s/folder/", (unsigned)w.port, m != NULL ? m->name : "moved");

    pudn_session *b = start(name, 0u, NULL);
    int before = atomic_load(&w.asked);

    CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
    CHECK(pudn_session_add_source(b, id, address) == PUDN_SDK_OK);

    if (m != NULL && !m->honest) {
      for (int wait = 0; wait < 200 && atomic_load(&w.asked) == before; ++wait) {
        usleep(20000);
      }

      CHECK(atomic_load(&w.asked) > before);
      CHECK(info_of(b, id).state != PUDN_STATE_SEEDING);
      CHECK(pudn_session_add_peer(b, id, honest) == PUDN_SDK_OK);
    }

    uint64_t asked = sdk_now_ms();

    (void)wait_state(b, id, PUDN_STATE_SEEDING);
    CHECK(m == NULL || !m->mute || (atomic_load(&g_mute_asked) > 2 && sdk_now_ms() - asked < 12000u));
    expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
    expect_same(b, id, "folder/small.mp4", "small.mp4");
    pudn_session_close(b);
  }

  /* Someone who skips to the end does not wait for all that lies before it */
  uint8_t tail[1000];

  snprintf(address, sizeof(address), "http://127.0.0.1:%u/%s/folder/", (unsigned)w.port, SLOW.name);

  pudn_session *late = start("wl", 0u, NULL);

  CHECK(pudn_session_add_link(late, link, NULL, id) == PUDN_SDK_OK && pudn_session_add_source(late, id, address) == PUDN_SDK_OK);
  (void)wait_state(late, id, PUDN_STATE_DOWNLOADING);
  CHECK(pudn_session_read(late, id, 0u, sizeof(tail), tail) == PUDN_SDK_OK);
  CHECK(pudn_session_read(late, id, BIG_BYTES - sizeof(tail), sizeof(tail), tail) == PUDN_SDK_OK);

  pudn_object_info skipped = info_of(late, id);

  fprintf(stderr, "skipped to the end with %u of %u blocks\n", (unsigned)skipped.done_blocks, (unsigned)skipped.block_count);
  CHECK(skipped.state == PUDN_STATE_DOWNLOADING && skipped.done_blocks * 2u < skipped.block_count);
  pudn_session_close(late);

  /* A stranger's link must not reach servers on this machine */
  sdk_web *web = NULL;
  pudn_buf text = { NULL, 0u, 0u, 0 };

  CHECK(sdk_web_open(address, 0, &web) == PUDN_SDK_OK && sdk_web_descriptor(web, &text) == PUDN_SDK_ERR_NET && text.len == 0u);
  sdk_web_close(web);

  static const char *const BAD[] = { "", "ftp://x/", "http://", "http://u@x/", "http://x/a b", "http://x/#f" };

  for (size_t i = 0u; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
    CHECK(pudn_session_add_source(a, seed_id, BAD[i]) == PUDN_SDK_ERR_ARG);
  }

  free(honest);
  free(link);
  pudn_session_close(a);
  web_stop(&w);
}

/* What the relay counts under this name */
static uint64_t relay_count(pudn_relay *relay, const char *name) {
  char key[64];
  char *text = NULL;

  CHECK(pudn_relay_status_json(relay, &text) == PUDN_SDK_OK);
  snprintf(key, sizeof(key), "\"%s\":", name);

  const char *found = strstr(text, key);

  CHECK(found != NULL);

  uint64_t value = strtoull(found + strlen(key), NULL, 10);

  pudn_sdk_free(text);

  return value;
}

static void wait_count(pudn_relay *relay, const char *name, uint64_t least) {
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (relay_count(relay, name) < least && sdk_now_ms() < deadline) {
    usleep(20000);
  }

  CHECK(relay_count(relay, name) >= least);
}

/* Shares the big file, and leaves only relays in the link */
static char *share_at_relays(pudn_session *s, char id[PUDN_SDK_ID_BYTES]) {
  char *link = share(s, "folder", id);
  char *peer = strstr(link, "&peer=");
  char *hint = strstr(link, "&relay=");

  CHECK(peer != NULL && hint != NULL && hint > peer);
  memmove(peer, hint, strlen(hint) + 1u);

  return link;
}

static void wait_blocks(pudn_session *s, const char *id, uint32_t least) {
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (info_of(s, id).done_blocks < least && sdk_now_ms() < deadline) {
    usleep(5000);
  }

  CHECK(info_of(s, id).done_blocks >= least);
}

static pudn_relay *relay_at(uint16_t port, char address[64]) {
  pudn_relay *relay = NULL;

  CHECK(pudn_relay_open(port, PUDN_REACH_THIS_MACHINE, NULL, &relay) == PUDN_SDK_OK);
  snprintf(address, 64u, "127.0.0.1:%u", (unsigned)pudn_relay_port(relay));

  return relay;
}

/* A hundred pieces at a rate, on a machine that wakes each sleeper late, and after a long pause */
static void test_pace(void) {
  uint64_t began = 5000000u, now = began, free_at = 0u;

  for (int i = 0; i < 100; ++i) {
    uint64_t at = sdk_pace_book(&free_at, 1000000u, now, 65536u);

    now = at > now ? at + 90000u : now;
  }

  CHECK(now - began > 6000000u && now - began < 7000000u);
  now += 60000000u;

  uint64_t sent = 0u;

  while (sdk_pace_book(&free_at, 1000000u, now, 65536u) <= now) {
    sent += 65536u;
  }

  CHECK(sent < 400000u);

  /* Who calls again at once is still known, and gains nothing by it */
  CHECK(!sdk_pace_is_settled(free_at, now) && !sdk_pace_is_settled(now, now) && sdk_pace_is_settled(free_at, now + 400000u));

  uint64_t fresh = 0u;

  (void)sdk_pace_book(&fresh, 1000000u, now, 1000u);
  CHECK(fresh < now && !sdk_pace_is_settled(fresh, now));
  CHECK(sdk_pace_book(&free_at, 0u, now, 65536u) == now);
}

/* Two seconds' worth of bytes at the limit take about two seconds, whoever sets it */
static void test_relay_limits(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  pudn_relay *relay = relay_at(0u, address);
  pudn_session *a = start("la", 0u, address);
  char *link = share_at_relays(a, seed_id);
  uint64_t rate = info_of(a, seed_id).total_bytes / 2u;

  for (int round = 0; round < 2; ++round) {
    pudn_relay_limit(relay, round == 0 ? rate : 0u, round == 1 ? rate : 0u, 0u);

    pudn_session *b = start("lb", 0u, NULL);
    uint64_t began = sdk_now_ms();

    CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
    (void)wait_state(b, id, PUDN_STATE_SEEDING);

    uint64_t took = sdk_now_ms() - began;

    if (took < 1500u || took >= 8000u) {
      fprintf(stderr, "round %d took %llu ms\n", round, (unsigned long long)took);
      tell_activity(b);
    }

    CHECK(took >= 1500u && took < 8000u);
    CHECK(pudn_session_remove(b, id, 1) == PUDN_SDK_OK);
    pudn_session_close(b);
  }

  CHECK(relay_count(relay, "bytesTotal") >= 2u * info_of(a, seed_id).total_bytes);
  CHECK(relay_count(relay, "sharers") == 1u && relay_count(relay, "offers") == 1u && relay_count(relay, "pairsTotal") >= 2u);
  free(link);
  pudn_session_close(a);
  pudn_relay_close(relay);
}

static void *drain_main(void *arg) {
  CHECK(pudn_relay_drain((pudn_relay *)arg, WAIT_MS) == PUDN_SDK_OK);

  return NULL;
}

/* A relay that dies is replaced by another in the link; one that drains leaves its port to the next */
static void test_relay_change(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], first_at[64], second_at[64], both[132];
  pudn_relay *first = relay_at(0u, first_at);
  pudn_relay *second = relay_at(0u, second_at);
  uint16_t port = pudn_relay_port(second);

  snprintf(both, sizeof(both), "%s,%s", first_at, second_at);

  pudn_session *a = start("ca", 2000000u, both);
  char *link = share_at_relays(a, seed_id);

  CHECK(strstr(link, "&relay=") != strrchr(link, '&'));
  wait_count(first, "offers", 1u);
  wait_count(second, "offers", 1u);

  pudn_session *b = start("cb", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  wait_blocks(b, id, 5u);
  pudn_relay_close(first);
  wait_count(second, "pairs", 1u);

  uint32_t before = info_of(b, id).done_blocks;

  wait_blocks(b, id, before + 3u);

  /* The second goes on carrying while a third takes its port */
  pthread_t thread;

  CHECK(pthread_create(&thread, NULL, drain_main, second) == 0);

  pudn_relay *third = NULL;
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  while (pudn_relay_open(port, PUDN_REACH_THIS_MACHINE, NULL, &third) != PUDN_SDK_OK && sdk_now_ms() < deadline) {
    usleep(20000);
  }

  CHECK(third != NULL && info_of(b, id).state != PUDN_STATE_SEEDING);
  wait_count(third, "offers", 1u);
  pudn_session_set_limits(a, 0u, 0u);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
  CHECK(pthread_join(thread, NULL) == 0);
  pudn_relay_close(second);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  pudn_relay_close(third);
}

/* Two ends of one connection find each other, and nobody else */
static void test_mirror(void) {
  sdk_mirror m;
  uint8_t key[32] = { 1u }, other[32] = { 2u };

  sdk_mirror_open(&m);
  CHECK(!sdk_mirror_met(&m, key) && !sdk_mirror_meet(&m, key));
  CHECK(!sdk_mirror_met(&m, key) && !sdk_mirror_meet(&m, other));
  CHECK(sdk_mirror_meet(&m, key) && sdk_mirror_met(&m, key) && !sdk_mirror_met(&m, other));

  for (uint32_t i = 0u; i < SDK_MIRROR_SLOTS; ++i) {
    other[1] = (uint8_t)(i + 1u);
    CHECK(!sdk_mirror_meet(&m, other));
  }

  CHECK(!sdk_mirror_met(&m, key)); /* Forgotten after that many others */
  sdk_mirror_close(&m);
}

/*
 * The only relay goes away in the middle of a download and comes back. A
 * downloader offers what it has as well, so the relay may lead it to itself.
 */
static void test_relay_returns(void) {
  static const uint32_t AWAY_MS[] = { 300u, 1500u, 6000u };
  char address[64], seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES];
  pudn_relay *relay = relay_at(0u, address);
  uint16_t port = pudn_relay_port(relay);
  pudn_session *a = start("back-a", 300000u, address);
  char *link = share_at_relays(a, seed_id);

  wait_count(relay, "offers", 1u);

  pudn_session *b = start("back-b", 0u, address);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);
  wait_blocks(b, id, 2u);

  for (size_t i = 0u; i < sizeof(AWAY_MS) / sizeof(AWAY_MS[0]); ++i) {
    pudn_relay_close(relay);
    usleep(AWAY_MS[i] * 1000u);

    uint32_t before = info_of(b, id).done_blocks;

    CHECK(before + 1u < info_of(b, id).block_count);
    relay = relay_at(port, address);

    uint64_t back = sdk_now_ms();

    wait_blocks(b, id, before + 1u);

    uint64_t took = sdk_now_ms() - back;

    printf("    away %u ms, going on after %llu ms\n", AWAY_MS[i], (unsigned long long)took);
    CHECK(took < 9500u);
  }

  pudn_session_set_limits(a, 0u, 0u);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  pudn_relay_close(relay);
}

/* A list that a link could not hold, or that is not one */
static void test_relay_list(void) {
  static const char *const BAD[] = { "a.example:1,b.example:1,c.example:1,d.example:1,e.example:1", "a.example:1,nonsense", "a.example:70000" };
  char *path = at("bad-relays");

  for (size_t i = 0u; i < sizeof(BAD) / sizeof(BAD[0]); ++i) {
    pudn_session *s = NULL;
    pudn_session_options options = { path, path, 0u, 0u, 1, 1, NULL, BAD[i], 0u, 0u, NULL };

    CHECK(pudn_session_open(&options, &s) == PUDN_SDK_ERR_ARG && s == NULL);
  }

  free(path);
}

/* A page's side of the relay, by hand */
static int page_open(uint16_t port, const char *headers, char *reply, size_t cap) {
  char head[512];
  size_t len = 0u;
  int fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, port, 2000);

  CHECK(fd >= 0);

  struct timeval wait = { 5, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
  pudn_net_no_sigpipe(fd);

  int size = snprintf(head, sizeof(head), "GET / HTTP/1.1\r\nHost: x\r\n%s\r\n", headers);

  CHECK(pudn_net_send_all(fd, head, (size_t)size) == PUDN_PLAYER_OK);

  while (len + 1u < cap && (len < 4u || memcmp(reply + len - 4u, "\r\n\r\n", 4u) != 0) && recv(fd, reply + len, 1u, 0) == 1) {
    ++len;
  }

  reply[len] = '\0';

  return fd;
}

#define PAGE_HEADERS "upgrade: WebSocket\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"

static void page_send(int fd, uint8_t first, const uint8_t *data, uint8_t len) {
  uint8_t frame[131] = { first, (uint8_t)(0x80u | len), 1u, 2u, 3u, 4u };

  for (uint8_t i = 0u; i < len; ++i) {
    frame[6u + i] = (uint8_t)(data[i] ^ (1u + (i & 3u)));
  }

  (void)pudn_net_send_all(fd, frame, 6u + (size_t)len);
}

static int is_closed(int fd) {
  uint8_t byte;
  ssize_t n = 1;

  while (n > 0) {
    n = recv(fd, &byte, 1u, 0);
  }

  return n == 0 || errno == ECONNRESET;
}

static void test_page_relay(void) {
  char reply[1024];
  uint8_t got[256];
  pudn_relay *relay = NULL;

  CHECK(pudn_relay_open(0u, PUDN_REACH_THIS_MACHINE, NULL, &relay) == PUDN_SDK_OK);

  uint16_t port = pudn_relay_port(relay);

  /* The key and answer printed in RFC 6455 */
  int fd = page_open(port, PAGE_HEADERS, reply, sizeof(reply));

  CHECK(strncmp(reply, "HTTP/1.1 101 ", 13u) == 0 && strstr(reply, "Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n") != NULL);
  page_send(fd, 0x89u, (const uint8_t *)"abc", 3u);
  CHECK(pudn_net_recv_all(fd, got, 5u) == PUDN_PLAYER_OK && memcmp(got, "\x8A\x03" "abc", 5u) == 0);

  /* One request, a byte to a frame, with a ping between: nobody has the object */
  uint8_t join[37] = { 'P', 'R', 'L', '2', 'G' };

  for (size_t i = 0u; i < sizeof(join); ++i) {
    page_send(fd, i == 0u ? 0x02u : i + 1u < sizeof(join) ? 0x00u : 0x80u, join + i, 1u);
    page_send(fd, 0x89u, NULL, 0u);
  }

  int refused = 0;

  while (!refused && pudn_net_recv_all(fd, got, 2u) == PUDN_PLAYER_OK) {
    size_t len = got[1];
    int binary = got[0] == 0x82u;

    CHECK(len < sizeof(got) && (len == 0u || pudn_net_recv_all(fd, got, len) == PUDN_PLAYER_OK));
    refused = binary && len == 1u && got[0] == 'N';
  }

  CHECK(refused);
  CHECK(is_closed(fd));
  close(fd);

  /* Not a WebSocket, or a broken one */
  static const char *const BAD_HEADERS[] = {
    "", "Upgrade: websocket\r\n", "Upgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: short\r\n",
    "Upgrade: websocket\r\nSec-WebSocket-Version: 12\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
  };

  for (size_t i = 0u; i < sizeof(BAD_HEADERS) / sizeof(BAD_HEADERS[0]); ++i) {
    fd = page_open(port, BAD_HEADERS[i], reply, sizeof(reply));
    CHECK(strncmp(reply, "HTTP/1.1 426 ", 13u) == 0 && is_closed(fd));
    close(fd);
  }

  static const uint8_t BAD_FRAMES[][14] = {
    { 0x82, 0x01, 'x' },                                        /* Not masked */
    { 0x81, 0x80 }, { 0xC2, 0x80 }, { 0x83, 0x80 },             /* Text, an extension, an unknown kind */
    { 0x09, 0x80 }, { 0x89, 0xFE, 0x00, 0x7E },                 /* A ping in pieces, and one too long */
    { 0x82, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, { 0x88, 0x80 }
  };

  for (size_t i = 0u; i < sizeof(BAD_FRAMES) / sizeof(BAD_FRAMES[0]); ++i) {
    fd = page_open(port, PAGE_HEADERS, reply, sizeof(reply));
    CHECK(pudn_net_send_all(fd, BAD_FRAMES[i], sizeof(BAD_FRAMES[i])) == PUDN_PLAYER_OK && is_closed(fd));
    close(fd);
  }

  unsigned seed = 99u;

  for (int round = 0; round < 200; ++round) {
    fd = page_open(port, PAGE_HEADERS, reply, sizeof(reply));

    for (size_t i = 0u; i < sizeof(got); ++i) {
      seed = seed * 1664525u + 1013904223u;
      got[i] = (uint8_t)(seed >> 24);
    }

    got[0] = round % 2 == 0 ? 0x82u : got[0];
    got[1] |= 0x80u;
    (void)pudn_net_send_all(fd, got, sizeof(got));
    close(fd);
  }

  /* It still answers, and closing it ends a page that says nothing */
  fd = page_open(port, PAGE_HEADERS, reply, sizeof(reply));
  CHECK(strncmp(reply, "HTTP/1.1 101 ", 13u) == 0);
  pudn_relay_close(relay);
  CHECK(is_closed(fd));
  close(fd);
}

#define FAR_DELAY_MS 60u
#define FAR_BYTES 65536u
#define FAR_REQUEST_BYTES 90u       /* One request for a block, as it goes over the wire */

/* A long line: what the downloader sends arrives late, and what waits in it is counted */
typedef struct {
  int fd;
  uint16_t to;
  _Atomic size_t most;
} far_line;

static void far_carry(far_line *f, int near, int far) {
  static uint8_t held[FAR_BYTES], data[FAR_BYTES];
  static struct { uint64_t due; size_t len; } parts[FAR_BYTES / 32u];
  size_t bytes = 0u, count = 0u;
  int open = 1;

  while (open) {
    struct pollfd fds[2] = { { near, POLLIN, 0 }, { far, POLLIN, 0 } };

    (void)poll(fds, 2u, 2);

    if (fds[0].revents != 0 && bytes < sizeof(held) && count < sizeof(parts) / sizeof(parts[0])) {
      ssize_t n = recv(near, held + bytes, sizeof(held) - bytes, 0);

      open = n > 0;

      if (n > 0) {
        parts[count].due = sdk_now_ms() + FAR_DELAY_MS;
        parts[count++].len = (size_t)n;
        bytes += (size_t)n;

        if (bytes > atomic_load(&f->most)) {
          atomic_store(&f->most, bytes);
        }
      }
    }

    if (open && fds[1].revents != 0) {
      ssize_t n = recv(far, data, sizeof(data), 0);

      open = n > 0 && pudn_net_send_all(near, data, (size_t)n) == PUDN_PLAYER_OK;
    }

    if (open && count > 0u && parts[0].due <= sdk_now_ms()) {
      size_t len = parts[0].len;

      open = pudn_net_send_all(far, held, len) == PUDN_PLAYER_OK;
      bytes -= len;
      memmove(held, held + len, bytes);
      memmove(parts, parts + 1, --count * sizeof(parts[0]));
    }
  }
}

static void *far_main(void *arg) {
  far_line *f = (far_line *)arg;

  for (;;) {
    int near = accept(f->fd, NULL, NULL);

    if (near < 0) {
      return NULL;
    }

    int far = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, f->to, 2000);

    if (far >= 0) {
      far_carry(f, near, far);
      close(far);
    }

    close(near);
  }
}

static void test_window(void) {
  char id[PUDN_SDK_ID_BYTES], seed_id[PUDN_SDK_ID_BYTES], address[64];
  uint16_t port = 0u;
  pthread_t thread;
  pudn_endpoint seeder;
  far_line f;
  pudn_session *a = start("fa", 0u, NULL);
  char *link = share(a, "folder", seed_id);
  char *peer = strstr(link, "&peer=");

  CHECK(peer != NULL);
  *peer = '\0';
  peer += strlen("&peer=");
  peer[strcspn(peer, "&")] = '\0';
  CHECK(pudn_endpoint_parse(peer, &seeder) == PUDN_PLAYER_OK);
  f.to = seeder.port;
  f.fd = pudn_peer_listen(0u, &port);
  atomic_init(&f.most, 0u);
  CHECK(f.fd >= 0 && pthread_create(&thread, NULL, far_main, &f) == 0);

  pudn_session *b = start("fb", 0u, NULL);

  snprintf(address, sizeof(address), "127.0.0.1:%u", (unsigned)port);
  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK && pudn_session_add_peer(b, id, address) == PUDN_SDK_OK);
  (void)wait_state(b, id, PUDN_STATE_SEEDING);
  expect_same(b, id, "folder/deep/big.bin", "deep/big.bin");

  size_t most = atomic_load(&f.most) / FAR_REQUEST_BYTES;

  if (most <= 4u || most > 256u) {
    fprintf(stderr, "at most %zu requests were on the way\n", most);
  }

  CHECK(most > 4u && most <= 256u);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);
  (void)shutdown(f.fd, SHUT_RDWR);
  close(f.fd);
  pthread_join(thread, NULL);
}

static void test_flat_calls(void) {
  pudn_session *a = start_flat("flat-a");
  pudn_session *b = start_flat("flat-b");
  char *path = at("folder/small.mp4");
  char *id = NULL;
  char *got = NULL;
  char *link = NULL;

  CHECK(pudn_session_add_flat(a, 3, path, "", 0, 0, "", 0, 0, &id) == PUDN_SDK_ERR_ARG && id == NULL);
  CHECK(pudn_session_add_flat(a, -1, path, "", 0, 0, "", 0, 0, &id) == PUDN_SDK_ERR_ARG && id == NULL);
  CHECK(pudn_session_add_flat(a, PUDN_SOURCE_PATH, path, "", (int64_t)1 << 40, 0, "", 0, 0, &id) == PUDN_SDK_ERR_ARG && id == NULL);
  CHECK(pudn_session_add_flat(a, PUDN_SOURCE_PATH, path, "", 0, 0, "", 0, 3, &id) == PUDN_SDK_ERR_ARG && id == NULL);
  CHECK(pudn_session_add_flat(a, PUDN_SOURCE_PATH, path, "renamed.mp4", 0, 1, "", 0, 0, &id) == PUDN_SDK_OK);
  CHECK(strlen(pudn_sdk_text(id)) == PUDN_SDK_ID_BYTES - 1u);
  (void)wait_state(a, id, PUDN_STATE_SEEDING);
  CHECK(pudn_session_share_link(a, id, &link) == PUDN_SDK_OK);
  CHECK(pudn_session_add_flat(b, PUDN_SOURCE_LINK, link, "", 0, 0, "", 0, 0, &got) == PUDN_SDK_OK);

  pudn_object_info info = wait_state(b, got, PUDN_STATE_SEEDING);

  CHECK(strcmp(info.name, "renamed.mp4") == 0 && info.is_signed);
  pudn_sdk_free(got);
  pudn_sdk_free(link);
  pudn_sdk_free(id);
  free(path);
  pudn_session_close(b);
  pudn_session_close(a);

  pudn_relay *relay = NULL;

  CHECK(pudn_relay_open_flat(65536, PUDN_REACH_THIS_MACHINE, "", &relay) == PUDN_SDK_ERR_ARG && relay == NULL);
  CHECK(pudn_relay_open_flat(0, PUDN_REACH_THIS_MACHINE, "", &relay) == PUDN_SDK_OK && pudn_relay_port(relay) != 0u);
  pudn_relay_close(relay);
}

static uint32_t times(const char *text, const char *word) {
  uint32_t n = 0u;

  for (const char *p = text; (p = strstr(p, word)) != NULL; p += strlen(word)) {
    ++n;
  }

  return n;
}

/* Asks until nothing is left and puts every answer behind the one before */
static char *activity_of(pudn_session *s, char epoch[32], unsigned long long *last) {
  pudn_buf all = { NULL, 0u, 0u, 0 };
  int more = 1;

  while (more) {
    char *json = NULL;

    CHECK(pudn_session_activity_json(s, *last, epoch, &json) == PUDN_SDK_OK);

    pudn_json_doc *doc = pudn_json_parse(json, strlen(json));

    CHECK(doc != NULL);

    const pudn_json_node *root = pudn_json_root(doc);
    uint64_t end = 0u;

    CHECK(pudn_json_u64(doc, root, "last", &end) == PUDN_PLAYER_OK && end >= *last);
    more = pudn_json_bool(doc, root, "more", 0);
    snprintf(epoch, 32u, "%s", pudn_json_str(doc, root, "epoch"));
    *last = end;
    pudn_buf_text(&all, json);
    pudn_json_free(doc);
    pudn_sdk_free(json);
  }

  return all.data;
}

/* Both ends tell the same blocks, a late reader gets them all, and one that lags starts over */
static void test_activity(void) {
  char seed_id[PUDN_SDK_ID_BYTES], id[PUDN_SDK_ID_BYTES], epoch[32] = "", late[32] = "", word[64];

  unsigned long long last = 0u;
  unsigned long long from = 0u;

  pudn_session *a = start("ta", 0u, NULL);
  char *link = share(a, "folder", seed_id);
  pudn_session *b = start("tb", 0u, NULL);

  CHECK(pudn_session_add_link(b, link, NULL, id) == PUDN_SDK_OK);

  char *first = activity_of(b, epoch, &last);

  CHECK(times(first, "\"fresh\":true") >= 1u && times(first, "\"event\":\"begin\"") >= 1u);

  uint32_t blocks = wait_state(b, id, PUDN_STATE_SEEDING).block_count;

  usleep(300000);

  char *rest = activity_of(b, epoch, &last);

  CHECK(times(rest, "\"fresh\":true") == 0u);
  CHECK(times(first, "\"kept\"") + times(rest, "\"kept\"") == blocks);
  CHECK(times(first, "\"event\":\"ask\"") + times(rest, "\"event\":\"ask\"") >= blocks);

  char *whole = activity_of(b, late, &from);

  CHECK(from == last && strcmp(late, epoch) == 0);
  CHECK(times(whole, "\"event\":\"begin\"") == 1u && times(whole, "\"event\":\"ready\"") == 1u);
  CHECK(times(whole, "\"kept\"") == blocks && strstr(whole, "deep/big.bin") != NULL && strstr(whole, "\"held\":[]") != NULL);
  snprintf(word, sizeof(word), "\"origins\":[[1,%u]]", blocks);
  CHECK(strstr(whole, word) != NULL);
  from = 0u;

  char *given = activity_of(a, late, &from);

  CHECK(times(given, "\"event\":\"sent\"") == blocks && times(given, "\"event\":\"caller\"") == 1u);

  /* An answer for another session, or from the future, is not continued */
  char *json = NULL;

  CHECK(pudn_session_activity_json(b, last, "elsewhere", &json) == PUDN_SDK_OK && strstr(json, "\"fresh\":true") != NULL);
  pudn_sdk_free(json);
  CHECK(pudn_session_activity_json(b, last + 9u, epoch, &json) == PUDN_SDK_OK && strstr(json, "\"fresh\":true") != NULL);
  pudn_sdk_free(json);
  CHECK(pudn_session_activity_json(b, 0u, NULL, &json) == PUDN_SDK_ERR_ARG);

  /* More reports than there is room for are kept as sums */
  sdk_object *o = sdk_object_find(b, id);

  for (uint32_t i = 0u; i < 40000u; ++i) {
    sdk_activity_note(o, ACTIVITY_ANSWER, (activity_facts) { 1u, i % blocks, 10u, 1000u, ANSWER_SPARE });
  }

  sdk_object_release(o);
  CHECK(pudn_session_activity_json(b, last, epoch, &json) == PUDN_SDK_OK && strstr(json, "\"fresh\":true") != NULL);
  pudn_sdk_free(json);
  from = 0u;

  char *many = activity_of(b, late, &from);
  const char *sum = strstr(many, "\"answers\":");

  CHECK(sum != NULL && strtoul(sum + strlen("\"answers\":"), NULL, 10) + times(many, "\"event\":\"answer\"") == 40000u + blocks);
  CHECK(strstr(many, word) != NULL);
  CHECK(pudn_session_remove(b, id, 1) == PUDN_SDK_OK);

  char *closed = activity_of(b, late, &from);

  CHECK(times(closed, "\"event\":\"close\"") == 1u);
  free(closed);
  free(many);
  free(given);
  free(whole);
  free(rest);
  free(first);
  free(link);
  pudn_session_close(b);
  pudn_session_close(a);

  /* What was sent before a restart is counted, but it is no speed */
  a = start("ta", 0u, NULL);
  usleep(1500000);
  CHECK(info_of(a, seed_id).uploaded_bytes > 0u && info_of(a, seed_id).up_rate == 0u);
  pudn_session_close(a);
}

typedef struct {
  char epoch[PUDN_SDK_TOKEN_BYTES];
  uint64_t at;
  int fresh, more;
  uint32_t objects, removed;
} heard;

/* One answer, and the place to ask from next */
static char *hear(pudn_session *s, heard *h) {
  char *text = NULL;

  CHECK(pudn_session_changes_json(s, h->at, h->epoch, &text) == PUDN_SDK_OK);

  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  CHECK(doc != NULL);

  const pudn_json_node *root = pudn_json_root(doc);
  const pudn_json_node *gone = pudn_json_get(doc, root, "removed");

  snprintf(h->epoch, sizeof(h->epoch), "%s", pudn_json_str(doc, root, "epoch"));
  CHECK(pudn_json_u64(doc, root, "at", &h->at) == PUDN_PLAYER_OK);
  h->fresh = pudn_json_bool(doc, root, "fresh", 0);
  h->more = pudn_json_bool(doc, root, "more", 0);
  h->objects = times(text, "\"streamUrl\":");
  h->removed = 0u;

  for (const pudn_json_node *n = pudn_json_first(doc, gone); n != NULL; n = pudn_json_next(doc, n)) {
    ++h->removed;
  }

  pudn_json_free(doc);

  return text;
}

static void hear_all(pudn_session *s, heard *h, uint32_t *objects) {
  *objects = 0u;

  do {
    free(hear(s, h));
    *objects += h->objects;
  } while (h->more);
}

#define MANY 700u

/* More objects than one answer holds, told once and then only where they differ */
static void test_changes(void) {
  static char ids[MANY][PUDN_SDK_ID_BYTES];
  char leaf[64];
  uint32_t told = 0u;
  pudn_session *s = start("many", 0u, NULL);
  char *folder = at("many-files");

  CHECK(sdk_make_folder(folder) == PUDN_SDK_OK);

  for (uint32_t i = 0u; i < MANY; ++i) {
    snprintf(leaf, sizeof(leaf), "many-files/%u.txt", i);
    write_random(leaf, 64u, i + 11u);

    char *path = at(leaf);

    CHECK(pudn_session_add_path(s, path, NULL, ids[i]) == PUDN_SDK_OK);
    free(path);
  }

  for (uint32_t i = 0u; i < MANY; ++i) {
    (void)wait_state(s, ids[i], PUDN_STATE_SEEDING);
  }

  heard h = { "", 0u, 0, 0, 0u, 0u };

  free(hear(s, &h));
  CHECK(h.fresh && h.more && h.objects == 500u);
  hear_all(s, &h, &told);
  CHECK(!h.fresh && told == MANY - 500u);
  hear_all(s, &h, &told);
  CHECK(!h.fresh && told == 0u && h.removed == 0u);

  heard other = { "", 0u, 0, 0, 0u, 0u };

  hear_all(s, &other, &told);
  CHECK(told == MANY); /* Another reader takes nothing from the first */

  CHECK(pudn_session_pause(s, ids[3]) == PUDN_SDK_OK);

  char *text = hear(s, &h);

  CHECK(!h.fresh && h.objects == 1u && strstr(text, ids[3]) != NULL && strstr(text, "\"state\":\"paused\"") != NULL);
  free(text);
  CHECK(pudn_session_remove(s, ids[5], 0) == PUDN_SDK_OK);
  text = hear(s, &h);
  CHECK(h.objects == 0u && h.removed == 1u && strstr(text, ids[5]) != NULL);
  free(text);

  heard stranger = h;

  snprintf(stranger.epoch, sizeof(stranger.epoch), "%s", "another");
  free(hear(s, &stranger));
  CHECK(stranger.fresh);

  /* Removals that are no longer remembered make the answer begin anew */
  heard late = h;

  for (uint32_t i = 10u; i < 10u + SDK_CHANGES_GONE + 1u; ++i) {
    CHECK(pudn_session_remove(s, ids[i], 0) == PUDN_SDK_OK);
  }

  free(hear(s, &late));
  CHECK(late.fresh);
  pudn_session_close(s);
  free(folder);
}

/* What was added stays when the program ends before the next whole save */
static void test_added_file(void) {
  char id[PUDN_SDK_ID_BYTES], late[PUDN_SDK_ID_BYTES];
  uint32_t count = 0u;
  static pudn_object_info all[4];
  pudn_session *s = start("added", 0u, NULL);

  free(share(s, "folder/small.mp4", id));
  pudn_session_close(s);

  char *state = at("added-state/session.json");
  char *added = at("added-state/added.jsonl");

  CHECK(access(added, F_OK) != 0);
  s = start("added", 0u, NULL);

  char *path = at("mutable.bin");

  CHECK(pudn_session_add_path(s, path, NULL, late) == PUDN_SDK_OK);

  sdk_object *o = sdk_object_find(s, late);

  CHECK(o != NULL);

  char *before = at("added-state/before");

  CHECK(sdk_persist_save(s) == PUDN_SDK_OK && access(added, F_OK) != 0);
  CHECK(sdk_persist_add(o) == PUDN_SDK_OK && rename(added, before) == 0);
  sdk_object_release(o);
  CHECK(pudn_session_remove(s, late, 0) == PUDN_SDK_OK);
  pudn_session_close(s);

  /* The line comes back with a cut one after it, as a crash leaves them */
  CHECK(rename(before, added) == 0);

  FILE *fp = fopen(added, "ab");

  CHECK(fp != NULL && fputs("\n{\"id\":\"0123", fp) >= 0 && fclose(fp) == 0);
  s = start("added", 0u, NULL);
  CHECK(pudn_session_list(s, all, 4u, &count) == PUDN_SDK_OK && count == 2u);
  (void)wait_state(s, late, PUDN_STATE_SEEDING);
  CHECK(sdk_persist_save(s) == PUDN_SDK_OK && access(added, F_OK) != 0);
  pudn_session_close(s);

  /* Without a session file the added ones are all there is */
  s = start("added", 0u, NULL);
  CHECK(pudn_session_list(s, all, 4u, &count) == PUDN_SDK_OK && count == 2u);
  pudn_session_close(s);
  CHECK(access(state, F_OK) == 0);
  free(before);
  free(path);
  free(state);
  free(added);
}

int main(int argc, char **argv) {
  if (argc != 2 && argc != 3) {
    return 2;
  }

  signal(SIGPIPE, SIG_IGN);
  snprintf(g_root, sizeof(g_root), "%s", argv[1]);

  char *deep = at("folder/deep");

  CHECK(sdk_make_folder(deep) == PUDN_SDK_OK);
  free(deep);
  write_random("folder/deep/big.bin", BIG_BYTES, 1u);
  write_random("folder/small.mp4", SMALL_BYTES, 2u);
  write_random("mutable.bin", SMALL_BYTES, 7u);
  write_random("empty.txt", 0u, 0u);

  static const struct { const char *name; void (*run)(void); } TESTS[] = {
    { "transfer, pause, restart, remove", test_transfer_and_restart },
    { "file selection and partial seeding", test_selection_and_swarm },
    { "blocks by how many hold them", test_choice }, { "the rarest block first", test_rarest },
    { "the fastest sources get the places", test_rank }, { "an untried source gets its turn", test_rank_untried },
    { "addresses where nobody answers", test_rank_dead },
    { "a source makes room, or is needed", test_make_room }, { "a fast source behind many slow ones", test_crowded_out },
    { "what a session did, block by block", test_activity },
    { "only what changed among many objects", test_changes }, { "new objects after a crash", test_added_file },
    { "gateway access and early seek", test_gateway },
    { "relay-only download", test_relay },
    { "what a relay may carry", test_relay_limits },
    { "one relay after another", test_relay_change }, { "a connection to ourselves", test_mirror }, { "a relay that returns", test_relay_returns },
    { "lists of relays", test_relay_list },
    { "a limit kept by a late machine", test_pace },
    { "web servers, good and bad", test_web_source },
    { "a page at a relay, good and bad", test_page_relay },
    { "a long line gets a wider window", test_window },
    { "finding peers from a bare link", test_directory },
    { "forty directory nodes, then half", test_directory_crowd },
    { "forged and broken directory packets", test_directory_hostile },
    { "both kinds of home router", test_router },
    { "lying peer, changed and damaged files", test_hostile_peers_and_files },
    { "a descriptor that never ends", test_endless_descriptor },
    { "a peer that barely sends", test_dripping_peer },
    { "one link opens one object", test_one_link_one_object },
    { "empty objects, bad input, dead links", test_edges },
    { "a second try after an error", test_second_try },
    { "places for callers", test_gate },
    { "flat calls", test_flat_calls }
  };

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
