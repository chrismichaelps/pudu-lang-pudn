/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Participants of the laboratory over real sockets: those who serve, honestly
 * or not, and those who call. How each misbehaves is one entry of a table.
 */
#include <stdatomic.h>
#include <string.h>

#include "digest.h"
#include "real.h"

#define SESSIONS_MOST 1024u
#define GREETING_TIME (5u * LAB_SECOND)
#define QUIET_TIME (60u * LAB_SECOND)
#define ANSWER_TIME (15u * LAB_SECOND)
#define TOGETHER 16u
#define FLOOD_LINES 32u
#define RETRY (250u * LAB_MS)

struct lab_peer {
  peer_plan plan;
  int listener;
  uint16_t port;
  pthread_t thread;
  pthread_mutex_t lock;
  atomic_int stopping;
  int lines[SESSIONS_MOST];
  uint32_t line_count;
  uint64_t free_at;
  lab_random random;
  peer_counts counts;
};

typedef struct {
  lab_peer *peer;
  int fd;
} visit;

typedef struct {
  lab_peer *peer;
  wire_session session;
  lab_text last;                 /* The frame sent before, as it was sealed */
} serving;

#define COUNT(p, what) do { (void)pthread_mutex_lock(&(p)->lock); (p)->counts.what++; (void)pthread_mutex_unlock(&(p)->lock); } while (0)

static uint32_t below(lab_peer *p, uint32_t bound) {
  (void)pthread_mutex_lock(&p->lock);

  uint32_t n = lab_random_below(&p->random, bound);

  (void)pthread_mutex_unlock(&p->lock);

  return n;
}

static int shows(lab_peer *p) {
  (void)pthread_mutex_lock(&p->lock);

  int yes = lab_random_chance(&p->random, p->plan.misbehaves);

  (void)pthread_mutex_unlock(&p->lock);

  return yes;
}

/* All sessions together keep to the speed of the participant */
static void pace(lab_peer *p, size_t bytes) {
  if (p->plan.upload > 0u) {
    uint64_t now = lab_now_us();

    (void)pthread_mutex_lock(&p->lock);
    p->free_at = (p->free_at > now ? p->free_at : now) + bytes * LAB_SECOND / p->plan.upload;

    uint64_t until = p->free_at;

    (void)pthread_mutex_unlock(&p->lock);

    while (lab_now_us() < until && !atomic_load(&p->stopping)) {
      uint64_t left = until - lab_now_us();

      lab_sleep_us(left < 50000u ? left : 50000u);
    }
  }
}

static int send_frame(serving *s, frame_kind kind, const void *body, size_t len) {
  s->last.len = 0u;
  session_seal(&s->session, (uint8_t)kind, 0u, (uint32_t)len, body, len, &s->last);

  return net_write(s->session.fd, s->last.data, s->last.len, lab_now_us() + QUIET_TIME);
}

/* Each returns what the session does next: 0 to go on, -1 to end it */
typedef int (*spoiling)(serving *s, const uint8_t *data, uint32_t len, uint32_t block);

static int late(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  (void)block;
  lab_sleep_us(500u * LAB_MS + below(s->peer, 1000u) * LAB_MS);

  return send_frame(s, KIND_BLOCK, data, len);
}

static int now_and_then(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  (void)block;

  return below(s->peer, 4u) == 0u ? -1 : send_frame(s, KIND_BLOCK, data, len);
}

static int damaged(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  uint8_t *copy = (uint8_t *)lab_alloc(len + 1u, 1u);

  (void)block;
  memcpy(copy, data, len);
  copy[len / 2u] ^= 1u;

  int rc = send_frame(s, KIND_BLOCK, copy, len > 0u ? len : 1u);

  lab_free(copy);

  return rc;
}

static int another(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  const wire_object *o = s->peer->plan.object;
  const wire_block *b = &o->blocks[(block + 1u) % o->count];

  return o->count > 1u ? send_frame(s, KIND_BLOCK, o->data + b->offset, b->length) : damaged(s, data, len, block);
}

static int shorter(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  (void)block;

  return send_frame(s, KIND_BLOCK, data, len > 1u ? len / 2u : 0u);
}

static int garbage(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  uint8_t noise[256];

  (void)data;
  (void)len;
  (void)block;
  (void)pthread_mutex_lock(&s->peer->lock);
  lab_random_fill(&s->peer->random, noise, sizeof(noise));
  (void)pthread_mutex_unlock(&s->peer->lock);

  return net_write(s->session.fd, noise, sizeof(noise), lab_now_us() + ANSWER_TIME);
}

static int again(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  if (s->last.len == 0u) {
    return send_frame(s, KIND_BLOCK, data, len);
  }

  (void)block;

  return net_write(s->session.fd, s->last.data, s->last.len, lab_now_us() + ANSWER_TIME);
}

static int nothing(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  (void)s;
  (void)data;
  (void)len;
  (void)block;

  return 0;
}

static int half(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  return block % 2u == 0u ? send_frame(s, KIND_BLOCK, NULL, 0u) : send_frame(s, KIND_BLOCK, data, len);
}

static int denied(serving *s, const uint8_t *data, uint32_t len, uint32_t block) {
  (void)data;
  (void)len;
  (void)block;

  return send_frame(s, KIND_BLOCK, NULL, 0u);
}

static const spoiling SPOILINGS[BEHAVIOUR_COUNT] = {
  [BEHAVIOUR_SLOW] = late, [BEHAVIOUR_UNRELIABLE] = now_and_then, [BEHAVIOUR_CORRUPT] = damaged, [BEHAVIOUR_SUBSTITUTE] = another,
  [BEHAVIOUR_TRUNCATE] = shorter, [BEHAVIOUR_MALFORMED] = garbage, [BEHAVIOUR_REPLAY] = again, [BEHAVIOUR_SILENT] = nothing,
  [BEHAVIOUR_SELECTIVE] = half, [BEHAVIOUR_FALSE_OFFER] = denied, [BEHAVIOUR_SYBIL] = denied
};

static int give_block(serving *s, const lab_text *asked) {
  lab_peer *p = s->peer;
  const wire_object *o = p->plan.object;
  int at = asked->len == 64u ? object_find(o, asked->data) : -1;

  COUNT(p, requests);

  if (at < 0) {
    COUNT(p, foreign);

    if ((p->plan.defects >> DEFECT_NO_AUTH & 1u) != 0u) {
      COUNT(p, foreign_served);

      return send_frame(s, KIND_BLOCK, "somebody else's", 15u);
    }

    return send_frame(s, KIND_BLOCK, NULL, 0u);
  }

  const wire_block *b = &o->blocks[at];
  spoiling spoil = SPOILINGS[p->plan.behaviour];

  pace(p, b->length);

  if (spoil != NULL && shows(p)) {
    COUNT(p, spoiled);

    return spoil(s, o->data + b->offset, b->length, (uint32_t)at);
  }

  COUNT(p, blocks);

  return send_frame(s, KIND_BLOCK, o->data + b->offset, b->length);
}

static int give_descriptor(serving *s) {
  const lab_text *d = &s->peer->plan.object->descriptor;
  uint8_t part[WIRE_PART + 1u];
  int rc = 0;

  for (size_t at = 0u; rc == 0 && at < d->len; at += WIRE_PART) {
    size_t take = d->len - at < WIRE_PART ? d->len - at : WIRE_PART;

    part[0] = at + take < d->len;
    memcpy(part + 1, d->data + at, take);
    rc = send_frame(s, KIND_DESC, part, take + 1u);
  }

  return rc;
}

static int answer(serving *s, int kind, const lab_text *body) {
  const wire_object *o = s->peer->plan.object;
  int ours = body->len >= 64u && memcmp(body->data, o->root, 64u) == 0;
  uint8_t yes = 1u;

  switch (kind) {
    case KIND_HAVE:
      yes = body->len == 64u && object_find(o, body->data) >= 0;

      return send_frame(s, KIND_HAVE, &yes, 1u);

    case KIND_GETB:
      return give_block(s, body);

    case KIND_PEX:
      return send_frame(s, KIND_PEX, NULL, 0u);

    case KIND_REG:
      return send_frame(s, KIND_REG, &yes, 1u);

    case KIND_DESC:
      return ours ? give_descriptor(s) : send_frame(s, KIND_DESC, NULL, 0u);

    case KIND_MAP: {
      size_t len = ours ? (o->count + 7u) / 8u : 0u;
      uint8_t *bits = (uint8_t *)lab_alloc(len + 1u, 1u);

      for (uint32_t i = 0u; ours && i < o->count; ++i) {
        bits[i / 8u] |= (uint8_t)(1u << (i % 8u));
      }

      int rc = send_frame(s, KIND_MAP, bits, len);

      lab_free(bits);

      return rc;
    }

    default:
      return -1;
  }
}

static int enter(lab_peer *p, int fd, int yes) {
  int done = 0;

  (void)pthread_mutex_lock(&p->lock);

  for (uint32_t i = 0u; !done && i < SESSIONS_MOST; ++i) {
    if (p->lines[i] == (yes ? -1 : fd)) {
      p->lines[i] = yes ? fd : -1;
      done = 1;
    }
  }

  p->line_count += yes ? (uint32_t)done : 0u;
  p->counts.sessions_most = p->line_count > p->counts.sessions_most ? p->line_count : p->counts.sessions_most;
  (void)pthread_mutex_unlock(&p->lock);

  return done;
}

static void leave(lab_peer *p, int fd) {
  (void)enter(p, fd, 0);
  net_close(fd);
  (void)pthread_mutex_lock(&p->lock);
  p->line_count--;
  (void)pthread_mutex_unlock(&p->lock);
}

static void *serve_one(void *arg) {
  visit *v = (visit *)arg;
  lab_peer *p = v->peer;
  int fd = v->fd;
  lab_text body = { NULL, 0u, 0u };
  serving s;

  lab_free(v);
  memset(&s, 0, sizeof(s));
  s.peer = p;

  if (session_answer(&s.session, fd, p->plan.object->root, CAPS_PLAIN, lab_now_us() + GREETING_TIME) != 0) {
    COUNT(p, refused);
  } else {
    COUNT(p, greetings);

    while (!atomic_load(&p->stopping)) {
      int kind = session_receive(&s.session, &body, lab_now_us() + QUIET_TIME);

      if (kind < 0 || kind == KIND_BYE || answer(&s, kind, &body) != 0) {
        break;
      }
    }
  }

  lab_text_free(&body);
  lab_text_free(&s.last);
  leave(p, fd);

  return NULL;
}

static void *serve_all(void *arg) {
  lab_peer *p = (lab_peer *)arg;

  while (!atomic_load(&p->stopping)) {
    int fd = net_accept(p->listener, lab_now_us() + 100u * LAB_MS);

    if (fd < 0) {
      lab_sleep_us(platform_cancelled() ? 10000u : 0u);

      continue;
    }

    if (!enter(p, fd, 1)) {
      net_close(fd);

      continue;
    }

    visit *v = (visit *)lab_alloc(1u, sizeof(*v));
    pthread_t thread;

    v->peer = p;
    v->fd = fd;

    if (platform_thread(&thread, serve_one, v) == 0) {
      (void)pthread_detach(thread);
    } else {
      lab_free(v);
      leave(p, fd);
    }
  }

  return NULL;
}

lab_peer *peer_serve(const peer_plan *plan, uint16_t port) {
  lab_peer *p = (lab_peer *)lab_alloc(1u, sizeof(*p));

  p->plan = *plan;
  p->random = lab_random_from(plan->seed, "peer");
  (void)pthread_mutex_init(&p->lock, NULL);

  for (uint32_t i = 0u; i < SESSIONS_MOST; ++i) {
    p->lines[i] = -1;
  }

  p->listener = net_listen(port, &p->port);

  if (p->listener < 0 || platform_thread(&p->thread, serve_all, p) != 0) {
    lab_die("a peer of the laboratory cannot listen");
  }

  return p;
}

uint16_t peer_port(const lab_peer *p) { return p->port; }

peer_counts peer_stop(lab_peer *p) {
  uint32_t left = 1u;

  atomic_store(&p->stopping, 1);
  (void)pthread_join(p->thread, NULL);
  net_close(p->listener);

  while (left > 0u) {
    (void)pthread_mutex_lock(&p->lock);
    left = p->line_count;

    for (uint32_t i = 0u; i < SESSIONS_MOST; ++i) {
      if (p->lines[i] >= 0) {
        net_abort(p->lines[i]);
      }
    }

    (void)pthread_mutex_unlock(&p->lock);
    lab_sleep_us(left > 0u ? 2000u : 0u);
  }

  peer_counts counts = p->counts;

  (void)pthread_mutex_destroy(&p->lock);
  lab_free(p);

  return counts;
}

/* Callers */

struct lab_caller {
  peer_plan plan;
  uint16_t *ports;
  uint32_t port_count;
  uint8_t *banned;
  uint8_t *data;
  uint64_t *have;
  uint32_t have_count;
  int wrong;
  pthread_t thread;
  atomic_int stopping;
  atomic_int state;
  lab_random random;
  peer_counts counts;
};

static int caller_goes_on(lab_caller *c) { return !atomic_load(&c->stopping) && !platform_cancelled(); }

static void rest(lab_caller *c, uint64_t us) {
  uint64_t until = lab_now_us() + us;

  while (caller_goes_on(c) && lab_now_us() < until) {
    lab_sleep_us(10000u);
  }
}

/* A few requests at a time, answered in order. Returns -1 for a peer that is not to be asked again. */
static int fetch_from(lab_caller *c, wire_session *s) {
  const wire_object *o = c->plan.object;
  lab_text body = { NULL, 0u, 0u };
  uint32_t next = 0u;
  int verdict = 0;

  while (verdict == 0 && c->have_count < o->count && next < o->count && caller_goes_on(c)) {
    uint32_t asked[TOGETHER];
    uint32_t count = 0u;

    for (; next < o->count && count < TOGETHER; ++next) {
      if (!bit_get(c->have, next)) {
        asked[count++] = next;
      }
    }

    for (uint32_t i = 0u; i < count; ++i) {
      if (session_send(s, KIND_GETB, o->blocks[asked[i]].digest, 64u, lab_now_us() + ANSWER_TIME) != 0) {
        count = 0u;
        verdict = 1;
      }
    }

    for (uint32_t i = 0u; verdict == 0 && i < count; ++i) {
      const wire_block *b = &o->blocks[asked[i]];
      char digest[65];

      if (session_receive(s, &body, lab_now_us() + ANSWER_TIME) != KIND_BLOCK) {
        verdict = 1;
      } else if (body.len > 0u || b->length == 0u) {
        sha256_hex(body.data, body.len, digest);

        int good = strcmp(digest, b->digest) == 0;

        c->counts.wrong_blocks += !good;

        if (!good && (c->plan.defects >> DEFECT_NO_VERIFY & 1u) == 0u) {
          verdict = -1;
        } else {
          size_t len = body.len < b->length ? body.len : b->length;

          memcpy(c->data + b->offset, body.data, len);
          bit_set(c->have, asked[i]);
          c->have_count++;
          c->wrong |= !good;
          c->counts.blocks++;
        }
      }
    }
  }

  lab_text_free(&body);

  return verdict;
}

static void download(lab_caller *c) {
  const wire_object *o = c->plan.object;
  uint32_t at = lab_random_below(&c->random, c->port_count);

  c->data = (uint8_t *)lab_alloc(o->size + 1u, 1u);
  c->have = (uint64_t *)lab_alloc((o->count + 63u) / 64u, sizeof(uint64_t));

  while (c->port_count > 0u && c->have_count < o->count && caller_goes_on(c)) {
    uint32_t i = at++ % c->port_count;
    int fd = c->banned[i] ? -1 : net_connect(c->ports[i], lab_now_us() + GREETING_TIME);
    wire_session s;
    uint32_t before = c->have_count;

    if (fd >= 0 && session_call(&s, fd, o->root, CAPS_PLAIN, NULL, lab_now_us() + GREETING_TIME) == 0) {
      c->counts.greetings++;
      c->banned[i] = fetch_from(c, &s) < 0;
      (void)session_send(&s, KIND_BYE, NULL, 0u, lab_now_us() + LAB_SECOND);
    }

    net_close(fd);

    if (c->have_count == before) {
      rest(c, RETRY);
    }
  }

  if (c->have_count == o->count) {
    atomic_store(&c->state, c->wrong || memcmp(c->data, o->data, o->size) != 0 ? 2 : 1);
  }
}

typedef void (*attack)(lab_caller *c, uint16_t port);

static void flood(lab_caller *c, uint16_t port) {
  int lines[FLOOD_LINES];

  for (uint32_t i = 0u; i < FLOOD_LINES; ++i) {
    lines[i] = net_connect(port, lab_now_us() + LAB_SECOND);
    c->counts.requests++;
  }

  rest(c, LAB_SECOND);

  for (uint32_t i = 0u; i < FLOOD_LINES; ++i) {
    net_close(lines[i]);
  }
}

static void intrude(lab_caller *c, uint16_t port) {
  static const wire_spoil SPOIL = { NULL, 1, 0 };
  int fd = net_connect(port, lab_now_us() + LAB_SECOND);
  wire_session s;

  if (fd >= 0) {
    c->counts.requests++;

    if (session_call(&s, fd, c->plan.object->root, CAPS_PLAIN, &SPOIL, lab_now_us() + GREETING_TIME) == 0) {
      c->counts.foreign_served++;
    } else {
      c->counts.refused++;
    }

    net_close(fd);
  }

  rest(c, 20u * LAB_MS);
}

/* Holds the link and asks for what the link does not cover */
static void pry(lab_caller *c, uint16_t port) {
  int fd = net_connect(port, lab_now_us() + LAB_SECOND);
  wire_session s;
  lab_text body = { NULL, 0u, 0u };
  char digest[65];
  uint8_t noise[32];

  if (fd >= 0 && session_call(&s, fd, c->plan.object->root, CAPS_PLAIN, NULL, lab_now_us() + GREETING_TIME) == 0) {
    for (uint32_t i = 0u; i < 16u && caller_goes_on(c); ++i) {
      lab_random_fill(&c->random, noise, sizeof(noise));
      lab_hex(noise, sizeof(noise), digest);
      c->counts.requests++;

      if (session_send(&s, i % 2u == 0u ? KIND_GETB : KIND_DESC, digest, 64u, lab_now_us() + ANSWER_TIME) != 0 ||
          session_receive(&s, &body, lab_now_us() + ANSWER_TIME) < 0) {
        break;
      }

      c->counts.foreign += body.len == 0u;
      c->counts.foreign_served += body.len > 0u;
    }
  }

  net_close(fd);
  lab_text_free(&body);
  rest(c, 50u * LAB_MS);
}

static void babble(lab_caller *c, uint16_t port) {
  int fd = net_connect(port, lab_now_us() + LAB_SECOND);
  wire_session s;
  uint8_t noise[512];

  if (fd >= 0 && session_call(&s, fd, c->plan.object->root, CAPS_PLAIN, NULL, lab_now_us() + GREETING_TIME) == 0) {
    lab_random_fill(&c->random, noise, sizeof(noise));
    c->counts.requests++;
    (void)net_write(fd, noise, sizeof(noise), lab_now_us() + LAB_SECOND);

    uint8_t back[64];

    (void)net_read_some(fd, back, sizeof(back), lab_now_us() + LAB_SECOND);
  }

  net_close(fd);
  rest(c, 20u * LAB_MS);
}

static const attack ATTACKS[BEHAVIOUR_COUNT] = {
  [BEHAVIOUR_FLOOD] = flood, [BEHAVIOUR_INTRUDER] = intrude, [BEHAVIOUR_COMPROMISED] = pry, [BEHAVIOUR_MALFORMED] = babble, [BEHAVIOUR_REPLAY] = babble
};

static void *call_all(void *arg) {
  lab_caller *c = (lab_caller *)arg;
  attack hostile = ATTACKS[c->plan.behaviour];

  if (hostile == NULL) {
    download(c);
  }

  while (hostile != NULL && c->port_count > 0u && caller_goes_on(c)) {
    hostile(c, c->ports[lab_random_below(&c->random, c->port_count)]);
  }

  return NULL;
}

lab_caller *caller_start(const peer_plan *plan, const uint16_t *ports, uint32_t count) {
  lab_caller *c = (lab_caller *)lab_alloc(1u, sizeof(*c));

  c->plan = *plan;
  c->port_count = count;
  c->ports = (uint16_t *)lab_alloc(count + 1u, sizeof(uint16_t));
  c->banned = (uint8_t *)lab_alloc(count + 1u, 1u);
  c->random = lab_random_from(plan->seed, "caller");

  for (uint32_t i = 0u; i < count; ++i) {
    c->ports[i] = ports[i];
  }

  if (platform_thread(&c->thread, call_all, c) != 0) {
    lab_die("the system allows no more threads");
  }

  return c;
}

int caller_state(lab_caller *c) { return atomic_load(&c->state); }

peer_counts caller_stop(lab_caller *c) {
  atomic_store(&c->stopping, 1);
  (void)pthread_join(c->thread, NULL);

  peer_counts counts = c->counts;

  lab_free(c->ports);
  lab_free(c->banned);
  lab_free(c->data);
  lab_free(c->have);
  lab_free(c);

  return counts;
}
