/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * A line between two programs. It carries a stream, so a lost packet shows as
 * the pause until it is sent again, and a damaged one as damaged bytes.
 */
#include <poll.h>
#include <stdatomic.h>
#include <string.h>

#include "real.h"

#define CHUNK 16384u
#define HELD_MOST (4u << 20)
#define CHUNKS_MOST 1024u

typedef struct chunk {
  struct chunk *next;
  uint64_t due;
  uint64_t taken;
  size_t len;
  size_t at;
  uint8_t data[];
} chunk;

typedef struct {
  int in;
  int out;
  int ended;
  int told;
  uint32_t chunks;
  size_t held;
  chunk *first;
  chunk *last;
  line_state line;
  uint64_t sender_free;
} way;

struct lab_proxy {
  int listener;
  uint16_t to;
  uint16_t port;
  pthread_t thread;
  pthread_mutex_t lock;
  atomic_uint blocked;
  atomic_int stopping;
  atomic_int open;
  lab_link links[2];             /* Ahead and back */
  uint64_t free_at[2];           /* When the next byte of that direction may leave, shared by every connection */
  lab_random random;
  line_counts counts;
};

typedef struct {
  lab_proxy *proxy;
  int fd;
} opening;

uint16_t proxy_port(const lab_proxy *p) { return p->port; }

static int take(lab_proxy *p, way *w, uint32_t dir) {
  const lab_link *link = &p->links[dir];
  uint8_t data[CHUNK];
  long n = net_read_some(w->in, data, sizeof(data), 0u);

  if (n <= 0) {
    w->ended = 1;

    return 0;
  }

  uint64_t taken = lab_now_us();

  (void)pthread_mutex_lock(&p->lock);

  /* The rate belongs to the proxy. Loss and order stay with this connection. */
  w->line.free_at = p->free_at[dir];

  transit t = line_send(link, &w->line, lab_now_us(), (uint64_t)n, &w->sender_free, 0u, 1, &p->random, &p->counts);

  p->free_at[dir] = w->line.free_at;

  int truncated = lab_random_chance(&p->random, link->truncate);
  uint32_t spot = lab_random_below(&p->random, (uint32_t)n);

  (void)pthread_mutex_unlock(&p->lock);

  if (t.broken) {
    return -1;
  }

  if (t.lost) {
    return 0;
  }

  if (t.damaged && !truncated) {
    data[spot] ^= 0x20u;
  }

  for (uint32_t copies = t.twice ? 2u : 1u; copies > 0u; --copies) {
    size_t len = truncated ? spot : (size_t)n;
    chunk *c = (chunk *)lab_alloc(1u, sizeof(*c) + len);

    c->due = t.arrives;
    c->taken = taken;
    c->len = len;
    memcpy(c->data, data, len);

    if (w->last != NULL) {
      w->last->next = c;
    } else {
      w->first = c;
    }

    w->last = c;
    w->held += len;
    w->chunks++;
  }

  return 0;
}

static int give(lab_proxy *p, way *w, uint64_t now) {
  while (w->first != NULL && w->first->due <= now) {
    chunk *c = w->first;
    long n = c->len > c->at ? net_write_some(w->out, c->data + c->at, c->len - c->at) : 0;

    if (n < 0) {
      return -1;
    }

    c->at += (size_t)n;

    if (c->at < c->len) {
      return 0;
    }

    uint64_t held = lab_now_us() - c->taken;

    (void)pthread_mutex_lock(&p->lock);
    p->counts.measured_delay_total += held;
    p->counts.measured_arrived++;
    (void)pthread_mutex_unlock(&p->lock);

    w->first = c->next;
    w->last = w->first != NULL ? w->last : NULL;
    w->held -= c->len;
    w->chunks--;
    lab_free(c);
  }

  if (w->ended && w->first == NULL && !w->told) {
    w->told = 1;
    net_finish(w->out);
  }

  return 0;
}

static void *carry(void *arg) {
  opening *o = (opening *)arg;
  lab_proxy *p = o->proxy;
  int here = o->fd;
  int there = net_connect(p->to, lab_now_us() + 5u * LAB_SECOND);
  way ways[2];

  lab_free(o);
  memset(ways, 0, sizeof(ways));
  ways[0].in = here;
  ways[0].out = there;
  ways[1].in = there;
  ways[1].out = here;

  while (there >= 0 && !atomic_load(&p->stopping) && !(ways[0].told && ways[1].told)) {
    struct pollfd f[2] = { { here, 0, 0 }, { there, 0, 0 } };
    uint32_t blocked = atomic_load(&p->blocked);
    uint64_t now = lab_now_us();
    uint64_t wait = 20000u;
    int over = 0;

    for (uint32_t i = 0u; i < 2u; ++i) {
      way *w = &ways[i];

      if ((blocked >> i & 1u) != 0u) {
        continue;
      }

      if (!w->ended && w->held < HELD_MOST && w->chunks < CHUNKS_MOST) {
        f[i].events |= POLLIN;
      }

      if (w->first != NULL && w->first->due <= now) {
        f[1u - i].events |= POLLOUT;
      } else if (w->first != NULL && w->first->due - now < wait) {
        wait = w->first->due - now;
      }
    }

    /* With no descriptor left this only waits, and it ends closer to its time than a sleep does */
    f[0].fd = f[0].events != 0 ? here : -1;
    f[1].fd = f[1].events != 0 ? there : -1;
    (void)poll(f, 2u, (int)((wait + 999u) / 1000u));

    now = lab_now_us();

    for (uint32_t i = 0u; i < 2u && !over; ++i) {
      if ((blocked >> i & 1u) == 0u) {
        over = ((f[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0 && (f[i].events & POLLIN) != 0 && take(p, &ways[i], i) != 0) || give(p, &ways[i], now) != 0;
      }
    }

    if (over) {
      break;
    }
  }

  for (uint32_t i = 0u; i < 2u; ++i) {
    while (ways[i].first != NULL) {
      chunk *c = ways[i].first;

      ways[i].first = c->next;
      lab_free(c);
    }
  }

  net_close(here);
  net_close(there);
  (void)atomic_fetch_sub(&p->open, 1);

  return NULL;
}

static void *listen_on(void *arg) {
  lab_proxy *p = (lab_proxy *)arg;

  while (!atomic_load(&p->stopping)) {
    int fd = net_accept(p->listener, lab_now_us() + 100u * LAB_MS);

    if (fd < 0) {
      if (platform_cancelled()) {
        lab_sleep_us(10000u);
      }

      continue;
    }

    opening *o = (opening *)lab_alloc(1u, sizeof(*o));
    pthread_t thread;

    o->proxy = p;
    o->fd = fd;
    (void)atomic_fetch_add(&p->open, 1);

    if (platform_thread(&thread, carry, o) == 0) {
      (void)pthread_detach(thread);
    } else {
      net_close(fd);
      lab_free(o);
      (void)atomic_fetch_sub(&p->open, 1);
    }
  }

  return NULL;
}

lab_proxy *proxy_new(uint16_t to, const lab_link *ahead, const lab_link *back, uint64_t seed) {
  lab_proxy *p = (lab_proxy *)lab_alloc(1u, sizeof(*p));

  p->to = to;
  p->links[0] = *ahead;
  p->links[1] = *back;
  p->random = lab_random_from(seed, "proxy");
  p->listener = net_listen(0u, &p->port);
  (void)pthread_mutex_init(&p->lock, NULL);

  if (p->listener < 0 || platform_thread(&p->thread, listen_on, p) != 0) {
    lab_die("a line between programs cannot be opened");
  }

  return p;
}

void proxy_set(lab_proxy *p, const lab_link *ahead, const lab_link *back) {
  (void)pthread_mutex_lock(&p->lock);
  p->links[0] = *ahead;
  p->links[1] = *back;
  (void)pthread_mutex_unlock(&p->lock);
}

void proxy_block(lab_proxy *p, uint32_t ways) { atomic_store(&p->blocked, ways); }

void proxy_counts(lab_proxy *p, line_counts *add) {
  (void)pthread_mutex_lock(&p->lock);
  add->bytes_sent += p->counts.bytes_sent;
  add->bytes_received += p->counts.bytes_received;
  add->packets_dropped += p->counts.packets_dropped;
  add->packets_resent += p->counts.packets_resent;
  add->messages_damaged += p->counts.messages_damaged;
  add->messages_lost += p->counts.messages_lost;
  add->messages_twice += p->counts.messages_twice;
  add->messages_reordered += p->counts.messages_reordered;
  add->messages += p->counts.messages;
  add->arrived += p->counts.arrived;
  add->queue_most = p->counts.queue_most > add->queue_most ? p->counts.queue_most : add->queue_most;
  add->delay_total += p->counts.delay_total;
  add->measured_delay_total += p->counts.measured_delay_total;
  add->measured_arrived += p->counts.measured_arrived;
  (void)pthread_mutex_unlock(&p->lock);
}

struct lab_gate {
  int listener;
  pthread_t thread;
  atomic_int stopping;
};

static void *gate_listen(void *arg) {
  lab_gate *g = (lab_gate *)arg;

  while (!atomic_load(&g->stopping)) {
    int fd = net_accept(g->listener, lab_now_us() + 100u * LAB_MS);

    if (fd >= 0) {
      net_close(fd);
    }
  }

  return NULL;
}

lab_gate *gate_new(uint16_t port) {
  lab_gate *g = (lab_gate *)lab_alloc(1u, sizeof(*g));

  g->listener = net_listen(port, NULL);

  if (g->listener < 0 || platform_thread(&g->thread, gate_listen, g) != 0) {
    lab_die("an address translation cannot listen");
  }

  return g;
}

void gate_free(lab_gate *g) {
  if (g != NULL) {
    atomic_store(&g->stopping, 1);
    (void)pthread_join(g->thread, NULL);
    net_close(g->listener);
    lab_free(g);
  }
}

void proxy_free(lab_proxy *p) {
  if (p != NULL) {
    atomic_store(&p->stopping, 1);
    (void)pthread_join(p->thread, NULL);
    net_close(p->listener);

    while (atomic_load(&p->open) > 0) {
      lab_sleep_us(2000u);
    }

    (void)pthread_mutex_destroy(&p->lock);
    lab_free(p);
  }
}
