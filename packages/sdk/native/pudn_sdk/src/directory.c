/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Distributed directory over UDP. Nodes and keys share one 256-bit space, and
 * a record lives on the nodes whose ids are closest to its key.
 *
 * Packet:   "PDR1", kind, 8-byte transaction, 32-byte sender id, body
 * Find:     key, then padding, so a reply is never larger than its question
 * Reply:    address seen, 8-byte token, count and records, count and nodes
 * Announce: key, token, kind, port
 *
 * A record always holds the address its announcement came from, and the token
 * proves the sender receives there. Nobody can list somebody else. A node keeps
 * its own offers too, and reports them with an empty address: "at mine".
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "directory.h"
#include "engine.h"
#include "pudn_accel.h"

#define MAGIC "PDR1"
#define HEAD_BYTES 45u
#define ADDRESS_BYTES 18u
#define TOKEN_BYTES 8u
#define FIND_BYTES 800u
#define ANNOUNCE_BYTES (HEAD_BYTES + 32u + TOKEN_BYTES + 3u)
#define REPLY_PROVIDERS 16u
#define REPLY_NODES 8u
#define BUCKETS 64u
#define BUCKET_NODES 8u
#define NODES_PER_HOST 2u
#define LOOKUPS 8u
#define LOOKUP_NODES 48u
#define LOOKUP_WIDTH 8u             /* Closest nodes a lookup must hear from */
#define LOOKUP_ASKING 4u
#define LOOKUP_FOUND 64u
#define PENDING 128u
#define RECORDS 8192u
#define RECORDS_PER_KEY 64u
#define RECORDS_PER_HOST 512u
#define RECORDS_OWN 4096u
#define CONTACTS 48u
#define WITNESSES 8u
#define RATE_SLOTS 1024u
#define RATE_PER_SEC 200u
#define POLL_MS 50
#define REPLY_WAIT_MS 1500u
#define RECORD_MS (30u * 60u * 1000u)
#define TOKEN_MS (5u * 60u * 1000u)
#define STALE_MS (5u * 60u * 1000u)
#define TEND_MS 5000u
#define RETRY_MIN_MS 2000u
#define RETRY_MAX_MS 60000u
#define MAX_FAILURES 3u

/* IPv4 is held in its mapped form, so one comparison covers both */
typedef struct {
  uint8_t ip[16];
  uint16_t port;
} node_address;

typedef struct {
  int used;
  uint8_t id[32];
  node_address at;
  uint64_t seen;
  uint32_t failures;
} table_node;

typedef enum { ASK_NOT_YET = 0, ASK_WAITING, ASK_ANSWERED, ASK_FAILED } ask_state;

typedef struct {
  uint8_t id[32];
  node_address at;
  ask_state state;
  uint8_t token[TOKEN_BYTES];
} lookup_node;

typedef struct {
  int used;
  uint32_t serial;
  directory_task task;
  int report;                       /* 0 for a lookup that only fills the table */
  lookup_node nodes[LOOKUP_NODES];  /* Closest first */
  uint32_t count;
  uint32_t found;
} lookup;

typedef struct {
  int used;
  uint8_t transaction[8];
  node_address at;
  uint64_t sent;
  int slot;                         /* Lookup it belongs to, or -1 */
  uint32_t serial;
} question;

typedef struct {
  uint8_t key[32];
  node_address at;
  uint8_t kind;
  uint64_t until;                   /* 0 for a free slot */
} record;

typedef struct {
  char address[PUDN_NET_ENDPOINT_BYTES];
  int fresh;
  int keep;
} contact;

typedef struct {
  uint8_t by[16];
  uint8_t ip[16];
  int used;
} witness;

struct sdk_directory {
  directory_host host;
  int fd;
  int family;
  _Atomic int stopping;
  pthread_t thread;
  uint8_t id[32];
  uint8_t secret[32];

  /* Shared with callers */
  pthread_mutex_t lock;
  contact contacts[CONTACTS];
  uint32_t contact_count;
  uint32_t contact_next;
  uint32_t node_count;
  char seen_as[PUDN_NET_HOST_BYTES];
  char good[DIRECTORY_SAVED_NODES][PUDN_NET_ENDPOINT_BYTES];
  uint32_t good_count;

  /* Only the directory's thread touches the rest */
  table_node table[BUCKETS][BUCKET_NODES];
  lookup lookups[LOOKUPS];
  uint32_t serial;
  question questions[PENDING];
  record *records;
  witness witnesses[WITNESSES];
  uint32_t witness_next;
  uint16_t rate[RATE_SLOTS];
  uint64_t rate_at;
  uint64_t tended;
  uint64_t retry_at;
  uint64_t retry_wait;
  uint64_t explored;
};

static int random_bytes(uint8_t *out, size_t len) {
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  int ok = fd >= 0 && read(fd, out, len) == (ssize_t)len;
  if (fd >= 0) {
    close(fd);
  }
  return ok;
}

/* Addresses */

typedef enum { SCOPE_NONE = 0, SCOPE_PUBLIC, SCOPE_PRIVATE, SCOPE_MACHINE } address_scope;

typedef struct {
  uint32_t network;
  uint32_t mask;
  address_scope scope;
} v4_range;

static const v4_range V4_RANGES[] = {
  { 0x00000000u, 0xFF000000u, SCOPE_NONE }, { 0x7F000000u, 0xFF000000u, SCOPE_MACHINE },
  { 0x0A000000u, 0xFF000000u, SCOPE_PRIVATE }, { 0xAC100000u, 0xFFF00000u, SCOPE_PRIVATE },
  { 0xC0A80000u, 0xFFFF0000u, SCOPE_PRIVATE }, { 0xA9FE0000u, 0xFFFF0000u, SCOPE_PRIVATE },
  { 0x64400000u, 0xFFC00000u, SCOPE_PRIVATE }, { 0xE0000000u, 0xE0000000u, SCOPE_NONE }
};

static int is_v4(const uint8_t ip[16]) {
  static const uint8_t MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
  return memcmp(ip, MAPPED, sizeof(MAPPED)) == 0;
}

static address_scope scope_of(const uint8_t ip[16]) {
  static const uint8_t ONE[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
  static const uint8_t ZERO[12] = { 0 };
  if (is_v4(ip)) {
    uint32_t v4 = (uint32_t)ip[12] << 24 | (uint32_t)ip[13] << 16 | (uint32_t)ip[14] << 8 | ip[15];
    for (size_t i = 0u; i < sizeof(V4_RANGES) / sizeof(V4_RANGES[0]); ++i) {
      if ((v4 & V4_RANGES[i].mask) == V4_RANGES[i].network) {
        return V4_RANGES[i].scope;
      }
    }
    return SCOPE_PUBLIC;
  }
  if (memcmp(ip, ONE, 16u) == 0) {
    return SCOPE_MACHINE;
  }
  if (memcmp(ip, ZERO, sizeof(ZERO)) == 0 || ip[0] == 0xFFu) {
    return SCOPE_NONE;
  }
  return (ip[0] & 0xFEu) == 0xFCu || (ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u) ? SCOPE_PRIVATE : SCOPE_PUBLIC;
}

/* A stranger may not send us to this machine or this network, nor learn of it */
static int may_share(const node_address *with, const node_address *what) {
  address_scope scope = scope_of(what->ip);
  return what->port != 0u && scope != SCOPE_NONE && scope <= scope_of(with->ip);
}

static int is_empty(const uint8_t ip[16]) {
  static const uint8_t NONE[16] = { 0 };
  return memcmp(ip, NONE, 16u) == 0;
}

static int same_address(const node_address *a, const node_address *b) {
  return a->port == b->port && memcmp(a->ip, b->ip, 16u) == 0;
}

static void write_address(uint8_t *out, const node_address *a) {
  memcpy(out, a->ip, 16u);
  out[16] = (uint8_t)(a->port >> 8);
  out[17] = (uint8_t)a->port;
}

static node_address read_address(const uint8_t *in) {
  node_address a;
  memcpy(a.ip, in, 16u);
  a.port = (uint16_t)((uint16_t)in[16] << 8 | in[17]);
  return a;
}

static void address_host(const uint8_t ip[16], char out[PUDN_NET_HOST_BYTES]) {
  out[0] = '\0';
  (void)inet_ntop(is_v4(ip) ? AF_INET : AF_INET6, is_v4(ip) ? ip + 12 : ip, out, PUDN_NET_HOST_BYTES);
}

static void address_text(const node_address *a, char out[PUDN_NET_ENDPOINT_BYTES]) {
  pudn_endpoint ep;
  address_host(a->ip, ep.host);
  ep.port = a->port;
  pudn_endpoint_format(&ep, out);
}

static int from_socket(const struct sockaddr_storage *in, node_address *out) {
  if (in->ss_family == AF_INET6) {
    const struct sockaddr_in6 *six = (const struct sockaddr_in6 *)in;
    memcpy(out->ip, &six->sin6_addr, 16u);
    out->port = ntohs(six->sin6_port);
    return 1;
  }
  if (in->ss_family == AF_INET) {
    const struct sockaddr_in *four = (const struct sockaddr_in *)in;
    memset(out->ip, 0, 10u);
    memset(out->ip + 10, 0xFF, 2u);
    memcpy(out->ip + 12, &four->sin_addr, 4u);
    out->port = ntohs(four->sin_port);
    return 1;
  }
  return 0;
}

static void send_packet(const sdk_directory *d, const node_address *to, const uint8_t *data, size_t len) {
  if (d->family == AF_INET6) {
    struct sockaddr_in6 six;
    memset(&six, 0, sizeof(six));
    six.sin6_family = AF_INET6;
    memcpy(&six.sin6_addr, to->ip, 16u);
    six.sin6_port = htons(to->port);
    (void)sendto(d->fd, data, len, MSG_DONTWAIT, (const struct sockaddr *)&six, sizeof(six));
  } else if (is_v4(to->ip)) {
    struct sockaddr_in four;
    memset(&four, 0, sizeof(four));
    four.sin_family = AF_INET;
    memcpy(&four.sin_addr, to->ip + 12, 4u);
    four.sin_port = htons(to->port);
    (void)sendto(d->fd, data, len, MSG_DONTWAIT, (const struct sockaddr *)&four, sizeof(four));
  }
}

/* Known nodes */

/* Negative when a is closer to key than b */
static int compare_distance(const uint8_t key[32], const uint8_t a[32], const uint8_t b[32]) {
  for (size_t i = 0u; i < 32u; ++i) {
    int delta = (int)(a[i] ^ key[i]) - (int)(b[i] ^ key[i]);
    if (delta != 0) {
      return delta;
    }
  }
  return 0;
}

static uint32_t bucket_of(const sdk_directory *d, const uint8_t id[32]) {
  uint32_t bit = 0u;
  while (bit < BUCKETS - 1u && ((d->id[bit / 8u] ^ id[bit / 8u]) & (0x80u >> (bit % 8u))) == 0u) {
    ++bit;
  }
  return bit;
}

static table_node *table_find(sdk_directory *d, const node_address *at) {
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES; ++i) {
    table_node *n = &d->table[i / BUCKET_NODES][i % BUCKET_NODES];
    if (n->used && same_address(&n->at, at)) {
      return n;
    }
  }
  return NULL;
}

/* One operator with one public address cannot fill the table */
static int host_is_full(const sdk_directory *d, const node_address *at) {
  uint32_t same = 0u;
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES; ++i) {
    const table_node *n = &d->table[i / BUCKET_NODES][i % BUCKET_NODES];
    same += n->used && memcmp(n->at.ip, at->ip, 16u) == 0 ? 1u : 0u;
  }
  return same >= NODES_PER_HOST && scope_of(at->ip) == SCOPE_PUBLIC;
}

static table_node *table_room(sdk_directory *d, const uint8_t id[32]) {
  table_node *bucket = d->table[bucket_of(d, id)];
  for (uint32_t i = 0u; i < BUCKET_NODES; ++i) {
    if (!bucket[i].used || bucket[i].failures > 0u) {
      return &bucket[i];
    }
  }
  return NULL;
}

/* Only nodes that answered a question of ours get here */
static void table_add(sdk_directory *d, const uint8_t id[32], const node_address *at, uint64_t now) {
  table_node *n = table_find(d, at);
  if (memcmp(id, d->id, 32u) == 0) {
    return;
  }
  if (n != NULL && memcmp(n->id, id, 32u) != 0) {
    n->used = 0; /* Restarted with a new id */
    n = NULL;
  }
  if (n == NULL && !host_is_full(d, at)) {
    n = table_room(d, id);
  }
  if (n != NULL) {
    n->used = 1;
    memcpy(n->id, id, 32u);
    n->at = *at;
    n->seen = now;
    n->failures = 0u;
  }
}

static void table_fail(sdk_directory *d, const node_address *at) {
  table_node *n = table_find(d, at);
  if (n != NULL && ++n->failures >= MAX_FAILURES) {
    char text[PUDN_NET_ENDPOINT_BYTES];
    address_text(at, text);
    n->used = 0;
    sdk_directory_contact(d, text, 0); /* Tried again if everybody is gone */
  }
}

/* The known nodes closest to key, nearest first */
static uint32_t table_closest(const sdk_directory *d, const uint8_t key[32], const table_node *out[], uint32_t cap) {
  uint32_t count = 0u;
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES; ++i) {
    const table_node *n = &d->table[i / BUCKET_NODES][i % BUCKET_NODES];
    uint32_t at = count;
    if (!n->used) {
      continue;
    }
    while (at > 0u && compare_distance(key, n->id, out[at - 1u]->id) < 0) {
      --at;
    }
    if (at < cap) {
      count += count < cap ? 1u : 0u;
      memmove(&out[at + 1u], &out[at], (count - at - 1u) * sizeof(out[0]));
      out[at] = n;
    }
  }
  return count;
}

/* Asking */

static void write_head(const sdk_directory *d, uint8_t *packet, char kind, const uint8_t transaction[8]) {
  memcpy(packet, MAGIC, 4u);
  packet[4] = (uint8_t)kind;
  memcpy(packet + 5, transaction, 8u);
  memcpy(packet + 13, d->id, 32u);
}

static int ask(sdk_directory *d, const node_address *to, const uint8_t key[32], int slot, uint64_t now) {
  uint8_t packet[FIND_BYTES];
  question *q = NULL;
  for (uint32_t i = 0u; i < PENDING && q == NULL; ++i) {
    q = d->questions[i].used ? NULL : &d->questions[i];
  }
  if (q == NULL || !random_bytes(q->transaction, sizeof(q->transaction))) {
    return 0;
  }
  q->used = 1;
  q->at = *to;
  q->sent = now;
  q->slot = slot;
  q->serial = slot >= 0 ? d->lookups[slot].serial : 0u;
  memset(packet, 0, sizeof(packet));
  write_head(d, packet, 'F', q->transaction);
  memcpy(packet + HEAD_BYTES, key, 32u);
  send_packet(d, to, packet, sizeof(packet));
  return 1;
}

static int is_asking(const sdk_directory *d, const node_address *at) {
  for (uint32_t i = 0u; i < PENDING; ++i) {
    if (d->questions[i].used && same_address(&d->questions[i].at, at)) {
      return 1;
    }
  }
  return 0;
}

static void lookup_add(sdk_directory *d, lookup *l, const uint8_t id[32], const node_address *at) {
  uint32_t where = l->count;
  if (memcmp(id, d->id, 32u) == 0) {
    return;
  }
  for (uint32_t i = 0u; i < l->count; ++i) {
    if (same_address(&l->nodes[i].at, at) || memcmp(l->nodes[i].id, id, 32u) == 0) {
      return;
    }
  }
  while (where > 0u && compare_distance(l->task.key, id, l->nodes[where - 1u].id) < 0) {
    --where;
  }
  if (where >= LOOKUP_NODES || (l->count == LOOKUP_NODES && l->nodes[LOOKUP_NODES - 1u].state == ASK_WAITING)) {
    return;
  }
  l->count += l->count < LOOKUP_NODES ? 1u : 0u;
  memmove(&l->nodes[where + 1u], &l->nodes[where], (l->count - where - 1u) * sizeof(l->nodes[0]));
  memset(&l->nodes[where], 0, sizeof(l->nodes[0]));
  memcpy(l->nodes[where].id, id, 32u);
  l->nodes[where].at = *at;
}

static int lookup_start(sdk_directory *d, const directory_task *task, int report) {
  const table_node *near[LOOKUP_WIDTH * 2u];
  for (uint32_t i = 0u; i < LOOKUPS; ++i) {
    lookup *l = &d->lookups[i];
    if (!l->used) {
      memset(l, 0, sizeof(*l));
      l->used = 1;
      l->serial = ++d->serial;
      l->task = *task;
      l->report = report;
      uint32_t count = table_closest(d, task->key, near, LOOKUP_WIDTH * 2u);
      for (uint32_t n = 0u; n < count; ++n) {
        lookup_add(d, l, near[n]->id, &near[n]->at);
      }
      return 1;
    }
  }
  return 0;
}

static lookup *lookup_for(sdk_directory *d, const question *q) {
  lookup *l = q->slot >= 0 ? &d->lookups[q->slot] : NULL;
  return l != NULL && l->used && l->serial == q->serial ? l : NULL;
}

static void lookup_mark(lookup *l, const node_address *at, ask_state state) {
  for (uint32_t i = 0u; l != NULL && i < l->count; ++i) {
    if (same_address(&l->nodes[i].at, at) && l->nodes[i].state == ASK_WAITING) {
      l->nodes[i].state = state;
    }
  }
}

/* Records kept for others */

static void token_for(const sdk_directory *d, const uint8_t ip[16], uint64_t period, uint8_t out[TOKEN_BYTES]) {
  uint8_t text[32u + 16u + 8u];
  uint8_t digest[32];
  memcpy(text, d->secret, 32u);
  memcpy(text + 32, ip, 16u);
  for (size_t i = 0u; i < 8u; ++i) {
    text[48u + i] = (uint8_t)(period >> (8u * i));
  }
  memset(digest, 0, sizeof(digest));
  (void)pudn_accel_sha256_raw(digest, text, sizeof(text));
  memcpy(out, digest, TOKEN_BYTES);
}

static int token_is_good(const sdk_directory *d, const uint8_t ip[16], const uint8_t *token, uint64_t now) {
  uint8_t want[TOKEN_BYTES];
  uint64_t period = now / TOKEN_MS;
  for (uint64_t back = 0u; back < 2u && back <= period; ++back) {
    uint8_t wrong = 0u;
    token_for(d, ip, period - back, want);
    for (size_t i = 0u; i < TOKEN_BYTES; ++i) {
      wrong |= (uint8_t)(want[i] ^ token[i]);
    }
    if (wrong == 0u) {
      return 1;
    }
  }
  return 0;
}

static void keep_record(sdk_directory *d, const uint8_t key[32], const node_address *at, uint8_t kind, uint64_t now) {
  record *slot = NULL;
  uint32_t same_key = 0u;
  uint32_t same_host = 0u;
  for (uint32_t i = 0u; i < RECORDS; ++i) {
    record *r = &d->records[i];
    if (r->until <= now) {
      slot = slot == NULL ? r : slot;
      continue;
    }
    int keyed = memcmp(r->key, key, 32u) == 0;
    if (keyed && r->kind == kind && same_address(&r->at, at)) {
      r->until = now + RECORD_MS;
      return;
    }
    same_key += keyed ? 1u : 0u;
    same_host += memcmp(r->at.ip, at->ip, 16u) == 0 ? 1u : 0u;
  }
  if (slot != NULL && same_key < RECORDS_PER_KEY && same_host < (is_empty(at->ip) ? RECORDS_OWN : RECORDS_PER_HOST)) {
    memcpy(slot->key, key, 32u);
    slot->at = *at;
    slot->kind = kind;
    slot->until = now + RECORD_MS;
  }
}

static uint8_t write_records(const sdk_directory *d, const uint8_t key[32], const node_address *to, uint8_t *out, uint64_t now) {
  uint32_t matching[RECORDS_PER_KEY];
  uint32_t total = 0u;
  uint32_t start = 0u;
  for (uint32_t i = 0u; i < RECORDS && total < RECORDS_PER_KEY; ++i) {
    const record *r = &d->records[i];
    if (r->until > now && memcmp(r->key, key, 32u) == 0 && !same_address(&r->at, to) && (is_empty(r->at.ip) || may_share(to, &r->at))) {
      matching[total++] = i;
    }
  }
  uint32_t count = total < REPLY_PROVIDERS ? total : REPLY_PROVIDERS;
  if (total > count && random_bytes((uint8_t *)&start, sizeof(start))) {
    start %= total; /* Different askers hear of different providers */
  } else {
    start = 0u;
  }
  for (uint32_t i = 0u; i < count; ++i) {
    const record *r = &d->records[matching[(start + i) % total]];
    out[i * (1u + ADDRESS_BYTES)] = r->kind;
    write_address(out + i * (1u + ADDRESS_BYTES) + 1u, &r->at);
  }
  return (uint8_t)count;
}

/* Everyone close enough has answered: leave the record with the closest */
static void lookup_finish(sdk_directory *d, lookup *l, uint64_t now) {
  uint8_t packet[ANNOUNCE_BYTES];
  uint8_t transaction[8];
  uint32_t told = 0u;
  if (l->task.offer) {
    node_address own;
    memset(&own, 0, sizeof(own));
    own.port = l->task.port;
    keep_record(d, l->task.key, &own, (uint8_t)l->task.kind, now);
  }
  for (uint32_t i = 0u; l->task.offer && i < l->count && told < LOOKUP_WIDTH; ++i) {
    if (l->nodes[i].state == ASK_ANSWERED && random_bytes(transaction, sizeof(transaction))) {
      write_head(d, packet, 'A', transaction);
      memcpy(packet + HEAD_BYTES, l->task.key, 32u);
      memcpy(packet + HEAD_BYTES + 32u, l->nodes[i].token, TOKEN_BYTES);
      packet[HEAD_BYTES + 32u + TOKEN_BYTES] = (uint8_t)l->task.kind;
      packet[HEAD_BYTES + 33u + TOKEN_BYTES] = (uint8_t)(l->task.port >> 8);
      packet[HEAD_BYTES + 34u + TOKEN_BYTES] = (uint8_t)l->task.port;
      send_packet(d, &l->nodes[i].at, packet, sizeof(packet));
      ++told;
    }
  }
  l->used = 0;
}

static void lookup_step(sdk_directory *d, uint32_t slot, uint64_t now) {
  lookup *l = &d->lookups[slot];
  uint32_t waiting = 0u;
  uint32_t close = 0u;
  for (uint32_t i = 0u; i < l->count; ++i) {
    waiting += l->nodes[i].state == ASK_WAITING ? 1u : 0u;
  }
  for (uint32_t i = 0u; i < l->count && close < LOOKUP_WIDTH && waiting < LOOKUP_ASKING; ++i) {
    if (l->nodes[i].state == ASK_NOT_YET && ask(d, &l->nodes[i].at, l->task.key, (int)slot, now)) {
      l->nodes[i].state = ASK_WAITING;
      ++waiting;
    }
    close += l->nodes[i].state != ASK_FAILED ? 1u : 0u;
  }
  if (waiting == 0u) {
    lookup_finish(d, l, now);
  }
}

/* Answering */

static void answer_find(sdk_directory *d, const node_address *from, const uint8_t *packet, size_t len, uint64_t now) {
  uint8_t reply[FIND_BYTES];
  const table_node *near[REPLY_NODES];
  const uint8_t *key = packet + HEAD_BYTES;
  if (len != FIND_BYTES) {
    return;
  }
  size_t at = HEAD_BYTES;
  write_head(d, reply, 'R', packet + 5);
  write_address(reply + at, from);
  at += ADDRESS_BYTES;
  token_for(d, from->ip, now / TOKEN_MS, reply + at);
  at += TOKEN_BYTES;
  reply[at] = write_records(d, key, from, reply + at + 1u, now);
  at += 1u + (size_t)reply[at] * (1u + ADDRESS_BYTES);
  size_t count_at = at++;
  reply[count_at] = 0u;
  uint32_t count = table_closest(d, key, near, REPLY_NODES);
  for (uint32_t i = 0u; i < count; ++i) {
    if (may_share(from, &near[i]->at) && !same_address(from, &near[i]->at)) {
      memcpy(reply + at, near[i]->id, 32u);
      write_address(reply + at + 32u, &near[i]->at);
      at += 32u + ADDRESS_BYTES;
      reply[count_at]++;
    }
  }
  send_packet(d, from, reply, at);
  /* Somebody new: they join the table if they answer us in turn */
  if (table_find(d, from) == NULL && table_room(d, packet + 13) != NULL && !host_is_full(d, from) && !is_asking(d, from)) {
    (void)ask(d, from, d->id, -1, now);
  }
}

static void answer_announce(sdk_directory *d, const node_address *from, const uint8_t *packet, size_t len, uint64_t now) {
  const uint8_t *body = packet + HEAD_BYTES;
  if (len != ANNOUNCE_BYTES || !token_is_good(d, from->ip, body + 32, now)) {
    return;
  }
  node_address at = *from;
  uint8_t kind = body[32u + TOKEN_BYTES];
  at.port = (uint16_t)((uint16_t)body[33u + TOKEN_BYTES] << 8 | body[34u + TOKEN_BYTES]);
  if (at.port != 0u && kind <= PROVIDER_RELAY) {
    keep_record(d, body, &at, kind, now);
  }
}

/* What most of the others say our address is */
static void hear_witness(sdk_directory *d, const node_address *by, const uint8_t ip[16]) {
  witness *w = NULL;
  uint32_t best = 0u;
  const uint8_t *winner = NULL;
  if (scope_of(ip) == SCOPE_NONE || scope_of(ip) > scope_of(by->ip)) {
    return;
  }
  for (uint32_t i = 0u; i < WITNESSES; ++i) {
    if (d->witnesses[i].used && memcmp(d->witnesses[i].by, by->ip, 16u) == 0) {
      w = &d->witnesses[i];
    }
  }
  if (w == NULL) {
    w = &d->witnesses[d->witness_next++ % WITNESSES];
  }
  w->used = 1;
  memcpy(w->by, by->ip, 16u);
  memcpy(w->ip, ip, 16u);
  for (uint32_t i = 0u; i < WITNESSES; ++i) {
    uint32_t votes = 0u;
    for (uint32_t j = 0u; d->witnesses[i].used && j < WITNESSES; ++j) {
      votes += d->witnesses[j].used && memcmp(d->witnesses[j].ip, d->witnesses[i].ip, 16u) == 0 ? 1u : 0u;
    }
    if (votes > best) {
      best = votes;
      winner = d->witnesses[i].ip;
    }
  }
  if (winner != NULL) {
    pthread_mutex_lock(&d->lock);
    address_host(winner, d->seen_as);
    pthread_mutex_unlock(&d->lock);
  }
}

static void hear_reply(sdk_directory *d, const node_address *from, const uint8_t *packet, size_t len, uint64_t now) {
  question *q = NULL;
  for (uint32_t i = 0u; i < PENDING && q == NULL; ++i) {
    question *c = &d->questions[i];
    q = c->used && memcmp(c->transaction, packet + 5, 8u) == 0 && same_address(&c->at, from) ? c : NULL;
  }
  size_t at = HEAD_BYTES + ADDRESS_BYTES + TOKEN_BYTES;
  if (q == NULL || len < at + 2u) {
    return;
  }
  size_t providers = packet[at];
  size_t nodes_at = at + 1u + providers * (1u + ADDRESS_BYTES);
  if (providers > REPLY_PROVIDERS || len < nodes_at + 1u || packet[nodes_at] > REPLY_NODES ||
      len != nodes_at + 1u + (size_t)packet[nodes_at] * (32u + ADDRESS_BYTES)) {
    return;
  }
  lookup *l = lookup_for(d, q);
  q->used = 0;
  node_address self = read_address(packet + HEAD_BYTES);
  hear_witness(d, from, self.ip);
  table_add(d, packet + 13, from, now);
  for (uint32_t i = 0u; l != NULL && i < l->count; ++i) {
    lookup_node *n = &l->nodes[i];
    if (same_address(&n->at, from) && n->state == ASK_WAITING) {
      /* An id that changed under us was made up by whoever told us of it */
      n->state = memcmp(n->id, packet + 13, 32u) == 0 ? ASK_ANSWERED : ASK_FAILED;
      memcpy(n->token, packet + HEAD_BYTES + ADDRESS_BYTES, TOKEN_BYTES);
    }
  }
  for (size_t i = 0u; l != NULL && l->report && i < providers && l->found < LOOKUP_FOUND; ++i) {
    const uint8_t *entry = packet + at + 1u + i * (1u + ADDRESS_BYTES);
    node_address provider = read_address(entry + 1);
    if (is_empty(provider.ip)) {
      memcpy(provider.ip, from->ip, 16u);
    }
    if (entry[0] <= PROVIDER_RELAY && may_share(from, &provider)) {
      char text[PUDN_NET_ENDPOINT_BYTES];
      address_text(&provider, text);
      l->found++;
      d->host.found(d->host.user, l->task.key, (provider_kind)entry[0], text);
    }
  }
  for (size_t i = 0u; i < packet[nodes_at]; ++i) {
    const uint8_t *entry = packet + nodes_at + 1u + i * (32u + ADDRESS_BYTES);
    node_address node = read_address(entry + 32);
    if (!may_share(from, &node)) {
      continue;
    }
    if (l != NULL) {
      lookup_add(d, l, entry, &node);
    } else if (table_find(d, &node) == NULL && table_room(d, entry) != NULL && memcmp(entry, d->id, 32u) != 0 && !is_asking(d, &node)) {
      (void)ask(d, &node, d->id, -1, now);
    }
  }
}

typedef struct {
  char kind;
  void (*handle)(sdk_directory *d, const node_address *from, const uint8_t *packet, size_t len, uint64_t now);
} packet_handler;

static const packet_handler PACKET_HANDLERS[] = { { 'F', answer_find }, { 'R', hear_reply }, { 'A', answer_announce } };

static int within_rate(sdk_directory *d, const node_address *from, uint64_t now) {
  uint32_t hash = 2166136261u;
  if (now - d->rate_at >= 1000u) {
    memset(d->rate, 0, sizeof(d->rate));
    d->rate_at = now;
  }
  for (size_t i = 0u; i < 16u; ++i) {
    hash = (hash ^ from->ip[i] ^ d->secret[i]) * 16777619u;
  }
  return ++d->rate[hash % RATE_SLOTS] <= RATE_PER_SEC;
}

static void receive(sdk_directory *d) {
  uint8_t packet[FIND_BYTES + 1u];
  struct pollfd pfd = { d->fd, POLLIN, 0 };
  int ready = poll(&pfd, 1u, POLL_MS);
  for (uint32_t i = 0u; ready > 0 && i < 256u; ++i) {
    struct sockaddr_storage addr;
    socklen_t addr_len = sizeof(addr);
    node_address from;
    ssize_t len = recvfrom(d->fd, packet, sizeof(packet), MSG_DONTWAIT, (struct sockaddr *)&addr, &addr_len);
    if (len < 0) {
      break;
    }
    uint64_t now = sdk_now_ms();
    if ((size_t)len < HEAD_BYTES || (size_t)len > FIND_BYTES || memcmp(packet, MAGIC, 4u) != 0 || !from_socket(&addr, &from) ||
        from.port == 0u || scope_of(from.ip) == SCOPE_NONE || !within_rate(d, &from, now)) {
      continue;
    }
    for (size_t h = 0u; h < sizeof(PACKET_HANDLERS) / sizeof(PACKET_HANDLERS[0]); ++h) {
      if ((uint8_t)PACKET_HANDLERS[h].kind == packet[4]) {
        PACKET_HANDLERS[h].handle(d, &from, packet, (size_t)len, now);
      }
    }
  }
}

/* Upkeep */

static void ask_contact(sdk_directory *d, const char *address, uint64_t now) {
  pudn_endpoint ep;
  char port[8];
  struct addrinfo hints;
  struct addrinfo *list = NULL;
  if (pudn_endpoint_parse(address, &ep) != PUDN_PLAYER_OK) {
    return;
  }
  memset(&hints, 0, sizeof(hints));
  hints.ai_socktype = SOCK_DGRAM;
  hints.ai_family = d->family == AF_INET ? AF_INET : AF_UNSPEC;
  snprintf(port, sizeof(port), "%u", (unsigned)ep.port);
  if (getaddrinfo(ep.host, port, &hints, &list) != 0) {
    return;
  }
  for (const struct addrinfo *a = list; a != NULL; a = a->ai_next) {
    struct sockaddr_storage storage;
    node_address at;
    memset(&storage, 0, sizeof(storage));
    memcpy(&storage, a->ai_addr, a->ai_addrlen);
    if (from_socket(&storage, &at) && scope_of(at.ip) != SCOPE_NONE && !is_asking(d, &at)) {
      (void)ask(d, &at, d->id, -1, now);
    }
  }
  freeaddrinfo(list);
}

/* New contacts are asked at once; all of them again while we know nobody */
static void ask_contacts(sdk_directory *d, int alone, uint64_t now) {
  char wanted[CONTACTS][PUDN_NET_ENDPOINT_BYTES];
  uint32_t count = 0u;
  int again = alone && now >= d->retry_at;
  pthread_mutex_lock(&d->lock);
  for (uint32_t i = 0u; i < d->contact_count; ++i) {
    if (d->contacts[i].fresh || again) {
      memcpy(wanted[count++], d->contacts[i].address, PUDN_NET_ENDPOINT_BYTES);
      d->contacts[i].fresh = 0;
    }
  }
  pthread_mutex_unlock(&d->lock);
  for (uint32_t i = 0u; i < count && !atomic_load(&d->stopping); ++i) {
    ask_contact(d, wanted[i], now);
  }
  if (again) {
    d->retry_wait = d->retry_wait * 2u < RETRY_MAX_MS ? d->retry_wait * 2u : RETRY_MAX_MS;
    d->retry_at = now + d->retry_wait;
  }
}

static void drop_unanswered(sdk_directory *d, uint64_t now) {
  for (uint32_t i = 0u; i < PENDING; ++i) {
    question *q = &d->questions[i];
    if (q->used && now - q->sent > REPLY_WAIT_MS) {
      q->used = 0;
      table_fail(d, &q->at);
      lookup_mark(lookup_for(d, q), &q->at, ASK_FAILED);
    }
  }
}

/* Refresh what callers may read */
static void note_good(sdk_directory *d) {
  char text[DIRECTORY_SAVED_NODES][PUDN_NET_ENDPOINT_BYTES];
  uint32_t good = 0u;
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES && good < DIRECTORY_SAVED_NODES; ++i) {
    const table_node *n = &d->table[i / BUCKET_NODES][i % BUCKET_NODES];
    if (n->used && n->failures == 0u) {
      address_text(&n->at, text[good++]);
    }
  }
  pthread_mutex_lock(&d->lock);
  memcpy(d->good, text, sizeof(text[0]) * good);
  d->good_count = good;
  pthread_mutex_unlock(&d->lock);
}

/* Check one quiet node, and explore now and then */
static void tend(sdk_directory *d, uint32_t nodes, uint64_t now) {
  table_node *oldest = NULL;
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES; ++i) {
    table_node *n = &d->table[i / BUCKET_NODES][i % BUCKET_NODES];
    if (n->used && now - n->seen > STALE_MS && (oldest == NULL || n->seen < oldest->seen) && !is_asking(d, &n->at)) {
      oldest = n;
    }
  }
  if (oldest != NULL) {
    (void)ask(d, &oldest->at, d->id, -1, now);
  }
  note_good(d);
  if (nodes > 0u && now - d->explored > 2u * STALE_MS) {
    directory_task task;
    memset(&task, 0, sizeof(task));
    memcpy(task.key, d->id, 32u);
    d->explored = now;
    (void)lookup_start(d, &task, 0);
  }
}

static uint32_t count_nodes(sdk_directory *d) {
  uint32_t count = 0u;
  for (uint32_t i = 0u; i < BUCKETS * BUCKET_NODES; ++i) {
    count += d->table[i / BUCKET_NODES][i % BUCKET_NODES].used ? 1u : 0u;
  }
  pthread_mutex_lock(&d->lock);
  int changed = d->node_count != count;
  d->node_count = count;
  pthread_mutex_unlock(&d->lock);
  if (changed) {
    note_good(d);
  }
  return count;
}

static int has_free_lookup(const sdk_directory *d) {
  for (uint32_t i = 0u; i < LOOKUPS; ++i) {
    if (!d->lookups[i].used) {
      return 1;
    }
  }
  return 0;
}

static void *directory_main(void *arg) {
  sdk_directory *d = (sdk_directory *)arg;
  while (!atomic_load(&d->stopping)) {
    directory_task task;
    receive(d);
    uint64_t now = sdk_now_ms();
    uint32_t nodes = count_nodes(d);
    drop_unanswered(d, now);
    ask_contacts(d, nodes == 0u, now);
    memset(&task, 0, sizeof(task));
    while (nodes > 0u && has_free_lookup(d) && d->host.next(d->host.user, now, &task)) {
      (void)lookup_start(d, &task, 1);
      memset(&task, 0, sizeof(task));
    }
    for (uint32_t i = 0u; i < LOOKUPS; ++i) {
      if (d->lookups[i].used) {
        lookup_step(d, i, now);
      }
    }
    if (nodes > 0u) {
      d->retry_wait = RETRY_MIN_MS;
      d->retry_at = 0u;
    }
    if (now - d->tended > TEND_MS) {
      d->tended = now;
      tend(d, nodes, now);
    }
  }
  return NULL;
}

/* Opening and closing */

static int bind_v6(uint16_t port, int local_only) {
  int fd = socket(AF_INET6, SOCK_DGRAM, 0);
  int off = 0;
  struct sockaddr_in6 addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin6_family = AF_INET6;
  addr.sin6_port = htons(port);
  if (local_only) {
    (void)inet_pton(AF_INET6, "::ffff:127.0.0.1", &addr.sin6_addr);
  }
  if (fd >= 0 && (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off)) != 0 ||
                  bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0)) {
    close(fd);
    return -1;
  }
  return fd;
}

static int bind_v4(uint16_t port, int local_only) {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(local_only ? INADDR_LOOPBACK : INADDR_ANY);
  if (fd >= 0 && bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

/*
 * NAME
 *      sdk_directory_open - join the directory
 *
 * DESCRIPTION
 *      Uses the UDP port with the same number as the caller's TCP port, so one
 *      address is enough to reach both.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK, PUDN_SDK_ERR_NET when the port is taken, or
 *      PUDN_SDK_ERR_OOM.
 */
int32_t sdk_directory_open(uint16_t port, int local_only, const directory_host *host, sdk_directory **out) {
  sdk_directory *d = (sdk_directory *)calloc(1u, sizeof(*d));
  *out = NULL;
  if (d == NULL) {
    return PUDN_SDK_ERR_OOM;
  }
  d->host = *host;
  d->records = (record *)calloc(RECORDS, sizeof(record));
  d->retry_wait = RETRY_MIN_MS;
  d->family = AF_INET6;
  d->fd = bind_v6(port, local_only);
  if (d->fd < 0) {
    d->family = AF_INET;
    d->fd = bind_v4(port, local_only);
  }
  int32_t rc = d->records == NULL ? PUDN_SDK_ERR_OOM : d->fd < 0 ? PUDN_SDK_ERR_NET : PUDN_SDK_OK;
  if (rc == PUDN_SDK_OK && (!random_bytes(d->id, sizeof(d->id)) || !random_bytes(d->secret, sizeof(d->secret)))) {
    rc = PUDN_SDK_ERR_IO;
  }
  pthread_mutex_init(&d->lock, NULL);
  *out = d; /* Before the thread starts, which may call the host at once */
  if (rc == PUDN_SDK_OK && pthread_create(&d->thread, NULL, directory_main, d) != 0) {
    rc = PUDN_SDK_ERR_OOM;
  }
  if (rc != PUDN_SDK_OK) {
    if (d->fd >= 0) {
      close(d->fd);
    }
    pthread_mutex_destroy(&d->lock);
    free(d->records);
    free(d);
    *out = NULL;
    return rc;
  }
  return PUDN_SDK_OK;
}

void sdk_directory_close(sdk_directory *d) {
  if (d == NULL) {
    return;
  }
  atomic_store(&d->stopping, 1);
  pthread_join(d->thread, NULL);
  close(d->fd);
  pthread_mutex_destroy(&d->lock);
  free(d->records);
  free(d);
}

/* When there are many, the oldest that need not be kept makes room */
void sdk_directory_contact(sdk_directory *d, const char *address, int keep) {
  pudn_endpoint ep;
  char text[PUDN_NET_ENDPOINT_BYTES];
  if (d == NULL || pudn_endpoint_parse(address, &ep) != PUDN_PLAYER_OK) {
    return;
  }
  pudn_endpoint_format(&ep, text);
  pthread_mutex_lock(&d->lock);
  uint32_t at = 0u;
  while (at < d->contact_count && strcmp(d->contacts[at].address, text) != 0) {
    ++at;
  }
  if (at == d->contact_count) {
    if (d->contact_count < CONTACTS) {
      d->contact_count++;
    } else {
      uint32_t tries = 0u;
      do {
        at = d->contact_next++ % CONTACTS;
      } while (d->contacts[at].keep && ++tries < CONTACTS);
    }
    memcpy(d->contacts[at].address, text, sizeof(text));
    d->contacts[at].fresh = 1;
    d->contacts[at].keep = 0;
  }
  d->contacts[at].keep |= keep;
  pthread_mutex_unlock(&d->lock);
}

void sdk_directory_contacts(sdk_directory *d, const char *list, int keep) {
  for (const char *p = list; p != NULL && *p != '\0';) {
    char text[PUDN_NET_ENDPOINT_BYTES];
    size_t len = strcspn(p, ", \n");
    if (len > 0u && len < sizeof(text)) {
      memcpy(text, p, len);
      text[len] = '\0';
      sdk_directory_contact(d, text, keep);
    }
    p += len + (p[len] != '\0' ? 1u : 0u);
  }
}

uint32_t sdk_directory_nodes(sdk_directory *d) {
  if (d == NULL) {
    return 0u;
  }
  pthread_mutex_lock(&d->lock);
  uint32_t count = d->node_count;
  pthread_mutex_unlock(&d->lock);
  return count;
}

/* The address others see us at; 0 while nobody has said */
int sdk_directory_seen_as(sdk_directory *d, char host[PUDN_NET_HOST_BYTES]) {
  host[0] = '\0';
  if (d != NULL) {
    pthread_mutex_lock(&d->lock);
    memcpy(host, d->seen_as, sizeof(d->seen_as));
    pthread_mutex_unlock(&d->lock);
  }
  return host[0] != '\0';
}

uint32_t sdk_directory_good(sdk_directory *d, char out[][PUDN_NET_ENDPOINT_BYTES], uint32_t cap) {
  if (d == NULL) {
    return 0u;
  }
  pthread_mutex_lock(&d->lock);
  uint32_t count = d->good_count < cap ? d->good_count : cap;
  memcpy(out, d->good, (size_t)count * PUDN_NET_ENDPOINT_BYTES);
  pthread_mutex_unlock(&d->lock);
  return count;
}
