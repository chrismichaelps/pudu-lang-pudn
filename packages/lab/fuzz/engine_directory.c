/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Packets that anybody can send to the directory. Its source is part of this
 * file, because the way in has no name outside of it. The directory here has
 * neither a thread nor a socket, so its answers go nowhere.
 */
#include "../../sdk/native/pudn_sdk/src/directory.c"
#include "engine_session.h"
#include "harness.h"

#define NOW (1000u * TOKEN_MS)
#define HEAD 3u                  /* Who sends it, and its length in two bytes */
#define GOOD_TOKEN 0x80u
#define SENDERS 7u

static int nothing_next(void *user, uint64_t now, directory_task *task) {
  (void)user;
  (void)now;
  (void)task;

  return 0;
}

static void found(void *user, const uint8_t key[DIRECTORY_KEY_BYTES], provider_kind kind, const char *address) {
  pudn_endpoint ep;

  (void)key;
  PROMISE(kind == PROVIDER_PEER || kind == PROVIDER_RELAY);
  PROMISE(pudn_endpoint_parse(address, &ep) == PUDN_PLAYER_OK);
  ++*(uint32_t *)user;
}

static node_address sender(uint32_t which) {
  static const uint8_t FIRST[SENDERS][4] = { { 127, 0, 0, 1 }, { 192, 168, 1, 7 }, { 203, 0, 113, 5 }, { 198, 51, 100, 9 }, { 8, 8, 4, 4 }, { 10, 0, 0, 3 }, { 1, 2, 3, 4 } };
  node_address at = { { 0u }, (uint16_t)(9000u + which) };

  at.ip[10] = 0xffu;
  at.ip[11] = 0xffu;
  memcpy(at.ip + 12, FIRST[which % SENDERS], 4u);

  return at;
}

/* An answer counts only when it was asked for, and nobody guesses the number of a question */
static void make_expected(const sdk_directory *d, uint8_t who, node_address *from, uint8_t *packet, size_t len) {
  if (len >= HEAD_BYTES && packet[4] == 'R') {
    const question *q = &d->questions[packet[5] % 16u];

    if (q->used) {
      memcpy(packet + 5, q->transaction, sizeof(q->transaction));
      *from = q->at;
    }
  }

  if (len == ANNOUNCE_BYTES && packet[4] == 'A' && (who & GOOD_TOKEN) != 0u) {
    token_for(d, from->ip, NOW / TOKEN_MS, packet + HEAD_BYTES + 32u);
  }
}

static void check(const sdk_directory *d) {
  for (uint32_t i = 0u; i < LOOKUPS; ++i) {
    const lookup *l = &d->lookups[i];

    PROMISE(l->count <= LOOKUP_NODES);
    PROMISE(l->found <= LOOKUP_FOUND);

    for (uint32_t n = 1u; n < l->count; ++n) {
      PROMISE(compare_distance(l->task.key, l->nodes[n - 1u].id, l->nodes[n].id) < 0);
    }
  }

  for (uint32_t i = 0u; i < RECORDS; ++i) {
    PROMISE(d->records[i].until <= NOW + RECORD_MS);
  }
}

void fuzz_directory(const uint8_t *data, size_t len) {
  sdk_directory *d = (sdk_directory *)calloc(1u, sizeof(*d));
  directory_task task = { { 0x55u }, 1, PROVIDER_PEER, 9000u };
  uint32_t count = 0u;

  if (d == NULL || (d->records = (record *)calloc(RECORDS, sizeof(record))) == NULL) {
    abort();
  }

  d->host.user = &count;
  d->host.next = nothing_next;
  d->host.found = found;
  d->fd = -1;
  d->family = AF_INET6;
  d->id[0] = 0x80u;
  pthread_mutex_init(&d->lock, NULL);

  /* Two that it knows, and one that it looks for */
  for (uint32_t i = 0u; i < 2u; ++i) {
    uint8_t id[32] = { (uint8_t)(0x40u + i) };
    node_address at = sender(i + 2u);

    table_add(d, id, &at, NOW);
  }

  (void)lookup_start(d, &task, 1);
  lookup_step(d, 0u, NOW);

  for (size_t at = 0u; at + HEAD <= len;) {
    uint8_t who = data[at];
    size_t take = (size_t)data[at + 1u] << 8 | data[at + 2u];
    size_t left = len - at - HEAD;
    node_address from = sender(who & 0x7fu);

    take = take < left ? take : left;

    uint8_t *packet = (uint8_t *)malloc(take > 0u ? take : 1u);

    if (packet == NULL) {
      abort();
    }

    memcpy(packet, data + at + HEAD, take);
    make_expected(d, who, &from, packet, take);
    hear(d, &from, packet, take, NOW);
    free(packet);
    at += HEAD + take;

    for (uint32_t i = 0u; i < LOOKUPS; ++i) {
      if (d->lookups[i].used) {
        lookup_step(d, i, NOW);
      }
    }

    check(d);
  }

  drop_unanswered(d, NOW + REPLY_WAIT_MS + 1u);
  pthread_mutex_destroy(&d->lock);
  free(d->records);
  free(d);
}
