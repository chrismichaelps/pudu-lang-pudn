/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Meeting point for peers that cannot accept connections. A seeder keeps one
 * control connection open and lists hashed meeting ids; a downloader asks for
 * one, the relay hands the seeder a ticket, and the seeder dials back. The two
 * sockets are then joined and carry the usual encrypted peer session.
 *
 * Join:    "PRL2", role, 32-byte id (role A: 16-byte ticket and zeros)
 * Roles:   C control, G get, A answer
 * Control: '+' id or '-' id or 'P' zeros upstream; 'D' id ticket downstream
 * Replies: 'O' joined or registered, 'N' nobody has it
 *
 * A page cannot open such a connection, so one that begins with a web request
 * becomes a WebSocket that carries the same bytes. One that begins with a TLS
 * greeting is opened first, when the relay has a certificate, and then treated
 * like any other.
 *
 * A relay is also a directory node, and lists itself for every meeting id that
 * is registered here, so a link needs to name no relay at all.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "engine.h"
#include "tls.h"
#include "tunnel.h"
#include "websocket.h"

#define RELAY_MAGIC "PRL2"
#define RELAY_JOIN_BYTES 37u
#define RELAY_MAX_CONNS 512u
#define RELAY_MAX_PER_HOST 32u
#define RELAY_MAX_IDS 512u
#define RELAY_CONTROL_IDLE_SEC 60
#define RELAY_JOIN_SEC 5
#define RELAY_ANSWER_MS 8000
#define RELAY_PAIR_IDLE_MS 60000
#define RELAY_SPLICE_BYTES 65536u
#define RELAY_OFFER_MS (10u * 60u * 1000u)
#define RELAY_LOOK_MS 1000u
#define RELAY_WEB_BUFFER (256 * 1024)
#define RELAY_LEAST_RATE 16384u     /* Slower than this and peers give each other up */
#define RELAY_NAP_US 100000u

/* Everyone behind one address, or behind one home's range of IPv6 addresses */
typedef struct relay_host {
  struct relay_host *next;
  char name[PUDN_NET_HOST_BYTES];
  uint32_t connections;
  uint32_t refs;
  uint64_t free_at;                 /* When its next byte may move, in microseconds */
} relay_host;

typedef struct relay_control {
  struct relay_control *next;
  int fd;
  uint8_t ids[RELAY_MAX_IDS][32];
  uint64_t offer_at[RELAY_MAX_IDS];
  uint32_t id_count;
} relay_control;

typedef struct relay_ticket {
  struct relay_ticket *next;
  uint8_t secret[16];
  int answer; /* Socket of the seeder once it dialed back */
} relay_ticket;

struct pudn_relay {
  pthread_mutex_t lock;
  pthread_cond_t changed;
  int fd;
  uint16_t port;
  int stopping;
  uint32_t live;
  uint32_t turn;
  int fds[RELAY_MAX_CONNS];         /* -1 for a free slot */
  relay_host *hosts;
  uint64_t rate, host_rate;         /* Bytes per second, 0 for no limit */
  uint32_t host_connections;
  uint64_t free_at;
  int draining;                     /* Nobody new, but whoever is joined may finish */
  int accepting;                    /* The accept thread is still to be joined */
  uint64_t since;
  uint32_t pairs;
  uint64_t carried, joined, missed, refused;
  relay_control *controls;
  relay_ticket *tickets;
  pthread_t accept_thread;
  sdk_directory *directory;
  sdk_tls_identity *identity;       /* NULL without a certificate; set once */
  uint64_t looked;                  /* Only the directory's thread uses it */
};

typedef struct {
  pudn_relay *relay;
  relay_host *host;
  uint32_t slot;
} relay_job;

/* Whom this thread works for */
static _Thread_local relay_host *t_host;

/* The relay's own end of a connection that came wrapped in something */
typedef struct {
  pudn_relay *relay;
  relay_host *host;
  int fd;
  void (*serve)(pudn_relay *r, int fd);
} relay_inner;

static int32_t hash_label(const char *label, const char *value, uint8_t out[32]) {
  char text[96];
  char hex[65];
  int len = snprintf(text, sizeof(text), "%s|%s", label, value);

  if (pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, hex) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  for (size_t i = 0u; i < 32u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    out[i] = (uint8_t)byte;
  }

  return PUDN_SDK_OK;
}

/* The relay never sees an object ID, only this hash of its root */
int32_t sdk_relay_meeting_id(const char *root_hex, uint8_t out[32]) {
  return hash_label("PUDN-RELAY-V1", root_hex, out);
}

/* Hashed once more, so the directory cannot be used to call a seeder */
static int32_t directory_key(const uint8_t meeting[32], uint8_t out[DIRECTORY_KEY_BYTES]) {
  char hex[65];

  for (size_t i = 0u; i < 32u; ++i) {
    snprintf(hex + 2u * i, 3u, "%02x", meeting[i]);
  }

  return hash_label("PUDN-DIRECTORY-V1", hex, out);
}

int32_t sdk_relay_directory_key(const char *root_hex, uint8_t out[DIRECTORY_KEY_BYTES]) {
  uint8_t meeting[32];
  int32_t rc = sdk_relay_meeting_id(root_hex, meeting);

  return rc == PUDN_SDK_OK ? directory_key(meeting, out) : rc;
}

static void set_wait(int fd, int sec) {
  struct timeval tv = { sec, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

/* Client side of a join; returns a socket ready for use, or an error code */
int32_t sdk_relay_join(const char *relay, char role, const uint8_t id[32], int public_only) {
  pudn_endpoint ep;
  uint8_t hello[RELAY_JOIN_BYTES];
  uint8_t reply = 0u;

  if (pudn_endpoint_parse(relay, &ep) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  int32_t fd = sdk_tunnel_leads_to(&ep) ? sdk_tunnel_open(&ep, public_only)
                                         : (public_only ? pudn_net_connect_public : pudn_net_connect)(ep.host, ep.port, PUDN_NET_CONNECT_TIMEOUT_MS);

  if (fd < 0) {
    return PUDN_SDK_ERR_NET;
  }

  set_wait(fd, RELAY_ANSWER_MS / 1000 + 2);
  memcpy(hello, RELAY_MAGIC, 4u);
  hello[4] = (uint8_t)role;
  memcpy(hello + 5, id, 32u);

  if (pudn_net_send_all(fd, hello, sizeof(hello)) != PUDN_PLAYER_OK ||
      pudn_net_recv_all(fd, &reply, 1u) != PUDN_PLAYER_OK || reply != 'O') {
    close(fd);

    return PUDN_SDK_ERR_NET;
  }

  return fd;
}

/* Count bytes and wait until both the relay and the one who asked for them may have more */
static void pace(pudn_relay *r, size_t bytes) {
  uint64_t now = sdk_now_ms() * 1000u;

  pthread_mutex_lock(&r->lock);

  uint64_t mine = sdk_pace_book(&t_host->free_at, r->host_rate, now, bytes);
  uint64_t all = sdk_pace_book(&r->free_at, r->rate, now, bytes);
  uint64_t until = mine > all ? mine : all;

  r->carried += bytes;

  while (!r->stopping && now < until) {
    pthread_mutex_unlock(&r->lock);
    usleep(until - now < RELAY_NAP_US ? (useconds_t)(until - now) : RELAY_NAP_US);
    now = sdk_now_ms() * 1000u;
    pthread_mutex_lock(&r->lock);
  }

  pthread_mutex_unlock(&r->lock);
}

static void splice(pudn_relay *r, int a, int b) {
  uint8_t *buf = (uint8_t *)malloc(RELAY_SPLICE_BYTES);
  struct pollfd fds[2] = { { a, POLLIN, 0 }, { b, POLLIN, 0 } };

  while (buf != NULL && poll(fds, 2u, RELAY_PAIR_IDLE_MS) > 0) {
    int open = 1;

    for (int i = 0; i < 2 && open; ++i) {
      if (fds[i].revents != 0) {
        ssize_t n = recv(fds[i].fd, buf, RELAY_SPLICE_BYTES, 0);

        if (n > 0) {
          pace(r, (size_t)n);
        }

        open = n > 0 && pudn_net_send_all(fds[1 - i].fd, buf, (size_t)n) == PUDN_PLAYER_OK;
      }
    }

    if (!open) {
      break;
    }
  }

  free(buf);
}

static int control_has(const relay_control *c, const uint8_t id[32]) {
  for (uint32_t i = 0u; i < c->id_count; ++i) {
    if (memcmp(c->ids[i], id, 32u) == 0) {
      return (int)i;
    }
  }

  return -1;
}

static void serve_control(pudn_relay *r, int fd, const uint8_t unused[32]) {
  (void)unused;

  uint8_t record[33];
  relay_control *c = (relay_control *)calloc(1u, sizeof(*c));

  if (c == NULL) {
    return;
  }

  c->fd = fd;
  set_wait(fd, RELAY_CONTROL_IDLE_SEC);
  pthread_mutex_lock(&r->lock);
  c->next = r->controls;
  r->controls = c;

  int ok = !r->draining && pudn_net_send_all(fd, "O", 1u) == PUDN_PLAYER_OK;

  pthread_mutex_unlock(&r->lock);

  while (ok && pudn_net_recv_all(fd, record, sizeof(record)) == PUDN_PLAYER_OK) {
    pthread_mutex_lock(&r->lock);

    int at = control_has(c, record + 1);

    if (record[0] == '+' && at < 0 && c->id_count < RELAY_MAX_IDS) {
      c->offer_at[c->id_count] = 0u;
      memcpy(c->ids[c->id_count++], record + 1, 32u);
    } else if (record[0] == '-' && at >= 0) {
      memmove(c->ids[at], c->ids[--c->id_count], 32u);
      c->offer_at[at] = c->offer_at[c->id_count];
    }

    ok = !r->stopping;
    pthread_mutex_unlock(&r->lock);
  }

  pthread_mutex_lock(&r->lock);

  for (relay_control **p = &r->controls; *p != NULL; p = &(*p)->next) {
    if (*p == c) {
      *p = c->next;
      break;
    }
  }

  pthread_mutex_unlock(&r->lock);
  free(c);
}

/* Tell one seeder of id about the ticket, taking turns between seeders */
static int call_seeder(pudn_relay *r, const uint8_t id[32], const uint8_t secret[16]) {
  uint8_t record[SDK_RELAY_RECORD_BYTES];
  uint32_t count = 0u;

  for (const relay_control *c = r->controls; c != NULL; c = c->next) {
    count += control_has(c, id) >= 0 ? 1u : 0u;
  }

  if (count == 0u) {
    return 0;
  }

  uint32_t pick = r->turn++ % count;

  record[0] = 'D';
  memcpy(record + 1, id, 32u);
  memcpy(record + 33, secret, 16u);

  for (const relay_control *c = r->controls; c != NULL; c = c->next) {
    if (control_has(c, id) >= 0 && pick-- == 0u) {
      /* Never block on a stalled seeder while holding the lock */
      return send(c->fd, record, sizeof(record), MSG_DONTWAIT) == (ssize_t)sizeof(record);
    }
  }

  return 0;
}

/* Call a seeder of id and wait for it. Returns its connection, or -1 when none came */
static int summon(pudn_relay *r, const uint8_t id[32]) {
  char hex[33];
  relay_ticket *t = (relay_ticket *)calloc(1u, sizeof(*t));

  if (t == NULL || sdk_random_hex(hex, 32u) != PUDN_SDK_OK) {
    free(t);

    return -1;
  }

  t->answer = -1;

  for (size_t i = 0u; i < 16u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    t->secret[i] = (uint8_t)byte;
  }

  pthread_mutex_lock(&r->lock);

  if (!r->draining && call_seeder(r, id, t->secret)) {
    struct timespec until;

    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += RELAY_ANSWER_MS / 1000;
    t->next = r->tickets;
    r->tickets = t;

    while (t->answer < 0 && !r->stopping && pthread_cond_timedwait(&r->changed, &r->lock, &until) == 0) {
    }

    relay_ticket **p = &r->tickets;

    while (*p != t) {
      p = &(*p)->next;
    }

    *p = t->next;
  }

  pthread_mutex_unlock(&r->lock);

  int answer = t->answer;

  free(t);

  return answer;
}

static void serve_get(pudn_relay *r, int fd, const uint8_t id[32]) {
  int answer = summon(r, id);

  pthread_mutex_lock(&r->lock);
  r->pairs += answer >= 0;
  r->joined += answer >= 0;
  r->missed += answer < 0;
  pthread_mutex_unlock(&r->lock);

  if (answer < 0) {
    (void)pudn_net_send_all(fd, "N", 1u);

    return;
  }

  set_wait(fd, RELAY_PAIR_IDLE_MS / 1000);
  set_wait(answer, RELAY_PAIR_IDLE_MS / 1000);

  if (pudn_net_send_all(answer, "O", 1u) == PUDN_PLAYER_OK && pudn_net_send_all(fd, "O", 1u) == PUDN_PLAYER_OK) {
    splice(r, fd, answer);
  }

  close(answer);
  pthread_mutex_lock(&r->lock);
  r->pairs--;
  pthread_cond_broadcast(&r->changed);
  pthread_mutex_unlock(&r->lock);
}

/* Hands a duplicate of fd to the waiting downloader */
static void serve_answer(pudn_relay *r, int fd, const uint8_t secret[16]) {
  pthread_mutex_lock(&r->lock);

  for (relay_ticket *t = r->tickets; t != NULL; t = t->next) {
    if (t->answer < 0 && memcmp(t->secret, secret, 16u) == 0) {
      t->answer = dup(fd);
      pthread_cond_broadcast(&r->changed);
      break;
    }
  }

  pthread_mutex_unlock(&r->lock);
}

typedef struct {
  char role;
  void (*serve)(pudn_relay *r, int fd, const uint8_t id[32]);
} relay_role;

static const relay_role ROLES[] = { { 'C', serve_control }, { 'G', serve_get }, { 'A', serve_answer } };

static void serve(pudn_relay *r, int fd) {
  uint8_t hello[RELAY_JOIN_BYTES];

  pudn_net_no_sigpipe(fd);
  set_wait(fd, RELAY_JOIN_SEC);

  if (pudn_net_recv_all(fd, hello, sizeof(hello)) != PUDN_PLAYER_OK || memcmp(hello, RELAY_MAGIC, 4u) != 0) {
    return;
  }

  for (size_t i = 0u; i < sizeof(ROLES) / sizeof(ROLES[0]); ++i) {
    if (hello[4] == (uint8_t)ROLES[i].role) {
      ROLES[i].serve(r, fd, hello + 5);
    }
  }
}

/* The lock is held for both of these */
static relay_host *host_of(pudn_relay *r, const char *address) {
  char name[PUDN_NET_HOST_BYTES];
  uint8_t ip[16];

  snprintf(name, sizeof(name), "%s", address);
  name[strcspn(name, "%")] = '\0';

  /* One home has a whole range, so counting single addresses would count nothing */
  if (inet_pton(AF_INET6, name, ip) == 1) {
    memset(ip + 8, 0, 8u);
    (void)inet_ntop(AF_INET6, ip, name, sizeof(name));
  }

  relay_host *h = r->hosts;

  while (h != NULL && strcmp(h->name, name) != 0) {
    h = h->next;
  }

  if (h == NULL && (h = (relay_host *)calloc(1u, sizeof(*h))) != NULL) {
    memcpy(h->name, name, sizeof(name));
    h->next = r->hosts;
    r->hosts = h;
  }

  return h;
}

/* A host is kept until its bookings are settled, or it could shed them by calling again */
static void drop_hosts(pudn_relay *r, int all) {
  uint64_t now = sdk_now_ms() * 1000u;

  for (relay_host **p = &r->hosts; *p != NULL;) {
    relay_host *h = *p;

    if (h->refs == 0u && (all || sdk_pace_is_settled(h->free_at, now))) {
      *p = h->next;
      free(h);
    } else {
      p = &h->next;
    }
  }
}

static void one_less(pudn_relay *r) {
  pthread_mutex_lock(&r->lock);
  t_host->refs--;
  r->live--;
  pthread_cond_broadcast(&r->changed);
  pthread_mutex_unlock(&r->lock);
}

static void *relay_inner_main(void *arg) {
  relay_inner inner = *(relay_inner *)arg;

  free(arg);
  t_host = inner.host;
  inner.serve(inner.relay, inner.fd);
  close(inner.fd);
  one_less(inner.relay);

  return NULL;
}

/* Have serve answer one end of a socket pair, and return the other end, or -1 */
static int open_inner(pudn_relay *r, void (*serve_it)(pudn_relay *r, int fd)) {
  int pair[2];
  pthread_t thread;
  relay_inner *inner = (relay_inner *)malloc(sizeof(*inner));

  if (inner == NULL || socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
    free(inner);

    return -1;
  }

  *inner = (relay_inner){ r, t_host, pair[1], serve_it };

  /* Room for a full window of requests while blocks fill the other direction */
  for (size_t i = 0u; i < 2u; ++i) {
    int room = RELAY_WEB_BUFFER;

    (void)setsockopt(pair[i], SOL_SOCKET, SO_SNDBUF, &room, sizeof(room));
    (void)setsockopt(pair[i], SOL_SOCKET, SO_RCVBUF, &room, sizeof(room));
  }

  pudn_net_no_sigpipe(pair[0]);
  set_wait(pair[0], RELAY_PAIR_IDLE_MS / 1000);
  pthread_mutex_lock(&r->lock);
  t_host->refs++;
  r->live++;
  pthread_mutex_unlock(&r->lock);

  if (pthread_create(&thread, NULL, relay_inner_main, inner) != 0) {
    free(inner);
    close(pair[0]);
    close(pair[1]);
    one_less(r);

    return -1;
  }

  pthread_detach(thread);

  return pair[0];
}

static void serve_page(pudn_relay *r, int fd) {
  pudn_net_set_deadline(RELAY_JOIN_SEC * 1000u, NULL, NULL);

  int32_t rc = sdk_websocket_accept(fd);

  pudn_net_set_deadline(0u, NULL, NULL);

  int plain = rc == PUDN_SDK_OK ? open_inner(r, serve) : -1;

  if (plain >= 0) {
    set_wait(fd, RELAY_PAIR_IDLE_MS / 1000);
    sdk_websocket_carry(fd, WS_SERVER, plain);
    close(plain);
  }
}

static void serve_open(pudn_relay *r, int fd);

static int open_behind_tls(void *user) {
  return open_inner((pudn_relay *)user, serve_open);
}

static void serve_secret(pudn_relay *r, int fd) {
  pthread_mutex_lock(&r->lock);

  sdk_tls_identity *identity = r->identity;

  pthread_mutex_unlock(&r->lock);

  if (identity != NULL) {
    sdk_tls_serve(identity, fd, open_behind_tls, r);
  }
}

/* How a connection begins tells what it is wrapped in */
typedef struct {
  const char *start;
  size_t len;
  void (*serve)(pudn_relay *r, int fd);
} relay_wrapping;

static const relay_wrapping WRAPPINGS[] = { { "GET ", 4u, serve_page }, { "\x16\x03", 2u, serve_secret } };

static void unwrap(pudn_relay *r, int fd, size_t kinds) {
  char start[4];

  void (*serve_it)(pudn_relay *r, int fd) = serve;
  pudn_net_no_sigpipe(fd);
  set_wait(fd, RELAY_JOIN_SEC);

  if (recv(fd, start, sizeof(start), MSG_PEEK | MSG_WAITALL) != (ssize_t)sizeof(start)) {
    return;
  }

  for (size_t i = 0u; i < kinds; ++i) {
    if (memcmp(start, WRAPPINGS[i].start, WRAPPINGS[i].len) == 0) {
      serve_it = WRAPPINGS[i].serve;
    }
  }

  serve_it(r, fd);
}

/* Inside TLS there may be a page, but never TLS again */
static void serve_open(pudn_relay *r, int fd) {
  unwrap(r, fd, 1u);
}

static void *relay_conn_main(void *arg) {
  relay_job job = *(relay_job *)arg;

  free(arg);

  pudn_relay *r = job.relay;
  int fd = r->fds[job.slot];

  t_host = job.host;
  unwrap(r, fd, sizeof(WRAPPINGS) / sizeof(WRAPPINGS[0]));
  pthread_mutex_lock(&r->lock);
  close(fd);
  r->fds[job.slot] = -1;
  t_host->connections--;
  t_host->refs--;
  r->live--;
  pthread_cond_broadcast(&r->changed);
  pthread_mutex_unlock(&r->lock);

  return NULL;
}

/* Reserve a slot, or refuse when the relay or this address is at its limit */
static int admit(pudn_relay *r, int fd, relay_job *job) {
  pudn_endpoint from;
  uint32_t slot = 0u;

  while (slot < RELAY_MAX_CONNS && r->fds[slot] >= 0) {
    ++slot;
  }

  drop_hosts(r, 0);

  if (slot == RELAY_MAX_CONNS || pudn_net_address(fd, 1, &from) != PUDN_PLAYER_OK) {
    return 0;
  }

  relay_host *h = host_of(r, from.host);

  if (h == NULL || (h->connections >= r->host_connections && !pudn_net_is_local(from.host))) {
    return 0;
  }

  h->connections++;
  h->refs++;
  r->fds[slot] = fd;
  r->live++;
  *job = (relay_job){ r, h, slot };

  return 1;
}

static void *relay_accept_main(void *arg) {
  pudn_relay *r = (pudn_relay *)arg;

  for (;;) {
    struct pollfd pfd = { r->fd, POLLIN, 0 };
    int ready = poll(&pfd, 1u, SDK_TICK_MS);

    pthread_mutex_lock(&r->lock);

    int stopping = r->stopping || r->draining;

    pthread_mutex_unlock(&r->lock);

    if (stopping) {
      return NULL;
    }

    int fd = ready > 0 ? accept(r->fd, NULL, NULL) : -1;

    if (fd < 0) {
      if (ready > 0) {
        usleep(10000);
      }

      continue;
    }

    relay_job *job = (relay_job *)malloc(sizeof(*job));

    pthread_mutex_lock(&r->lock);

    pthread_t thread;
    int taken = job != NULL && admit(r, fd, job);

    if (taken && pthread_create(&thread, NULL, relay_conn_main, job) == 0) {
      pthread_detach(thread);
      job = NULL;
    } else if (taken) {
      job->host->connections--;
      job->host->refs--;
      r->fds[job->slot] = -1;
      r->live--;
      taken = 0;
    }

    r->refused += !taken;
    pthread_mutex_unlock(&r->lock);

    if (!taken) {
      close(fd);
    }

    free(job);
  }
}

/* The next registered id to list this relay under */
static int next_offer(void *user, uint64_t now, directory_task *task) {
  pudn_relay *r = (pudn_relay *)user;
  int due = 0;

  if (now - r->looked < RELAY_LOOK_MS) {
    return 0;
  }

  pthread_mutex_lock(&r->lock);

  for (relay_control *c = r->controls; c != NULL && !due; c = c->next) {
    for (uint32_t i = 0u; i < c->id_count && !due; ++i) {
      if (now >= c->offer_at[i] && directory_key(c->ids[i], task->key) == PUDN_SDK_OK) {
        c->offer_at[i] = now + RELAY_OFFER_MS;
        task->offer = 1;
        task->kind = PROVIDER_RELAY;
        task->port = r->port;
        due = 1;
      }
    }
  }

  pthread_mutex_unlock(&r->lock);
  r->looked = due ? r->looked : now;

  return due;
}

static void ignore_found(void *user, const uint8_t key[DIRECTORY_KEY_BYTES], provider_kind kind, const char *address) {
  (void)user;
  (void)key;
  (void)kind;
  (void)address;
}

int32_t pudn_relay_open(uint16_t port, pudn_reach reach, const char *directory, pudn_relay **out) {
  int local_only = reach == PUDN_REACH_THIS_MACHINE;

  if (out == NULL || (int)reach < PUDN_REACH_OPEN || reach > PUDN_REACH_THIS_MACHINE) {
    return PUDN_SDK_ERR_ARG;
  }

  *out = NULL;

  pudn_relay *r = (pudn_relay *)calloc(1u, sizeof(*r));

  if (r == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  r->fd = local_only ? pudn_peer_listen(port, &r->port) : pudn_net_listen_any(port, &r->port);

  if (r->fd < 0) {
    free(r);

    return PUDN_SDK_ERR_NET;
  }

  pthread_mutex_init(&r->lock, NULL);
  pthread_cond_init(&r->changed, NULL);
  r->host_connections = RELAY_MAX_PER_HOST;
  r->since = sdk_now_ms();

  for (uint32_t i = 0u; i < RELAY_MAX_CONNS; ++i) {
    r->fds[i] = -1;
  }

  const directory_host host = { r, next_offer, ignore_found };
  int32_t rc = reach == PUDN_REACH_QUIET ? PUDN_SDK_OK : sdk_directory_open(r->port, local_only, &host, &r->directory);

  if (rc == PUDN_SDK_OK && pthread_create(&r->accept_thread, NULL, relay_accept_main, r) != 0) {
    rc = PUDN_SDK_ERR_OOM;
  }

  if (rc != PUDN_SDK_OK) {
    sdk_directory_close(r->directory);
    close(r->fd);
    pthread_cond_destroy(&r->changed);
    pthread_mutex_destroy(&r->lock);
    free(r);

    return rc;
  }

  r->accepting = 1;
  sdk_directory_contacts(r->directory, directory, 1);
  *out = r;

  return PUDN_SDK_OK;
}

/* A second certificate would pull the first from under open connections */
int32_t pudn_relay_secure(pudn_relay *r, const char *certificate, const char *key) {
  sdk_tls_identity *identity = NULL;

  if (r == NULL || certificate == NULL || key == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  int32_t rc = sdk_tls_identity_open(certificate, key, &identity);

  pthread_mutex_lock(&r->lock);

  if (rc == PUDN_SDK_OK && r->identity != NULL) {
    rc = PUDN_SDK_ERR_BUSY;
  } else if (rc == PUDN_SDK_OK) {
    r->identity = identity;
    identity = NULL;
  }

  pthread_mutex_unlock(&r->lock);
  sdk_tls_identity_close(identity);

  return rc;
}

uint16_t pudn_relay_port(const pudn_relay *r) {
  return r->port;
}

/* A rate of 0 is no limit, and 0 connections the usual number */
void pudn_relay_limit(pudn_relay *r, uint64_t rate, uint64_t host_rate, uint32_t host_connections) {
  pthread_mutex_lock(&r->lock);
  r->rate = rate > 0u && rate < RELAY_LEAST_RATE ? RELAY_LEAST_RATE : rate;
  r->host_rate = host_rate > 0u && host_rate < RELAY_LEAST_RATE ? RELAY_LEAST_RATE : host_rate;
  r->host_connections = host_connections == 0u ? RELAY_MAX_PER_HOST : host_connections;
  r->free_at = 0u;

  for (relay_host *h = r->hosts; h != NULL; h = h->next) {
    h->free_at = 0u;
  }

  pthread_mutex_unlock(&r->lock);
}

int32_t pudn_relay_status_json(pudn_relay *r, char **out) {
  pudn_buf text = { NULL, 0u, 0u, 0 };
  uint32_t open = 0u, sharers = 0u, offers = 0u;
  int64_t left = 0;

  pthread_mutex_lock(&r->lock);

  for (uint32_t i = 0u; i < RELAY_MAX_CONNS; ++i) {
    open += r->fds[i] >= 0;
  }

  for (const relay_control *c = r->controls; c != NULL; c = c->next) {
    ++sharers;
    offers += c->id_count;
  }

  pudn_buf_printf(&text,
                  "{\"uptimeSeconds\":%llu,\"draining\":%s,\"connections\":%u,\"connectionLimit\":%u,\"sharers\":%u,\"offers\":%u,\"pairs\":%u,"
                  "\"pairsTotal\":%llu,\"notFoundTotal\":%llu,\"refusedTotal\":%llu,\"bytesTotal\":%llu,\"rateLimit\":%llu,\"hostRateLimit\":%llu",
                  (unsigned long long)((sdk_now_ms() - r->since) / 1000u), r->draining ? "true" : "false", open, RELAY_MAX_CONNS, sharers, offers, r->pairs,
                  (unsigned long long)r->joined, (unsigned long long)r->missed, (unsigned long long)r->refused, (unsigned long long)r->carried,
                  (unsigned long long)r->rate, (unsigned long long)r->host_rate);

  sdk_tls_identity *identity = r->identity;

  pthread_mutex_unlock(&r->lock);

  if (identity != NULL && sdk_tls_identity_lasts(identity, &left)) {
    pudn_buf_printf(&text, ",\"certificateSecondsLeft\":%lld", (long long)left);
  }

  pudn_buf_printf(&text, "}");

  if (text.failed) {
    pudn_buf_free(&text);

    return PUDN_SDK_ERR_OOM;
  }

  *out = text.data;

  return PUDN_SDK_OK;
}

/* Give up the port, so another program can have it */
static void stop_accepting(pudn_relay *r) {
  if (r->accepting) {
    r->accepting = 0;
    pthread_join(r->accept_thread, NULL);
    close(r->fd);
    sdk_directory_close(r->directory);
    r->directory = NULL;
  }
}

/*
 * NAME
 *      pudn_relay_drain - take nobody new and let open transfers finish
 *
 * DESCRIPTION
 *      The port is free when this begins to wait, so a newer relay can start
 *      beside this one. Sharers are sent away at once and register there.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK once nothing is carried any more, or
 *      PUDN_SDK_ERR_BUSY when wait_ms passed first.
 */
int32_t pudn_relay_drain(pudn_relay *r, uint32_t wait_ms) {
  uint64_t until = sdk_now_ms() + wait_ms;

  pthread_mutex_lock(&r->lock);
  r->draining = 1;
  pthread_mutex_unlock(&r->lock);
  stop_accepting(r);
  pthread_mutex_lock(&r->lock);

  for (const relay_control *c = r->controls; c != NULL; c = c->next) {
    (void)shutdown(c->fd, SHUT_RDWR);
  }

  while (r->pairs > 0u && sdk_now_ms() < until) {
    pthread_mutex_unlock(&r->lock);
    usleep(RELAY_NAP_US);
    pthread_mutex_lock(&r->lock);
  }

  int left = r->pairs > 0u;

  pthread_mutex_unlock(&r->lock);

  return left ? PUDN_SDK_ERR_BUSY : PUDN_SDK_OK;
}

void pudn_relay_close(pudn_relay *r) {
  if (r == NULL) {
    return;
  }

  pthread_mutex_lock(&r->lock);
  r->stopping = 1;
  pthread_cond_broadcast(&r->changed);
  pthread_mutex_unlock(&r->lock);
  stop_accepting(r);
  pthread_mutex_lock(&r->lock);

  for (uint32_t i = 0u; i < RELAY_MAX_CONNS; ++i) {
    if (r->fds[i] >= 0) {
      (void)shutdown(r->fds[i], SHUT_RDWR);
    }
  }

  while (r->live > 0u) {
    pthread_cond_wait(&r->changed, &r->lock);
  }

  pthread_mutex_unlock(&r->lock);
  sdk_tls_identity_close(r->identity);
  drop_hosts(r, 1);
  pthread_cond_destroy(&r->changed);
  pthread_mutex_destroy(&r->lock);
  free(r);
}
