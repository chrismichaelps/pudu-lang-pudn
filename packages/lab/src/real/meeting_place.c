/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Meeting places of the laboratory: a relay that carries what it cannot read,
 * and a directory that tells who has an object. Both can be made to fail.
 */
#include <poll.h>
#include <stdatomic.h>
#include <string.h>

#include "digest.h"
#include "real.h"

#define LINES_MOST 1024u
#define IDS_MOST 512u
#define RECORDS_MOST 1024u
#define JOIN_TIME (5u * LAB_SECOND)
#define ANSWER_TIME (8u * LAB_SECOND)

typedef struct {
  uint8_t id[32];
  int fd;                        /* The control connection of the holder */
} holding;

typedef struct {
  uint8_t ticket[16];
  int other;                     /* The holder who dialed back, or -1 */
  int used;
} pairing;

typedef struct {
  uint8_t key[32];
  uint8_t kind;
  uint16_t port;
} record;

struct lab_meeting {
  int fd;
  uint16_t port;
  int is_relay;
  behaviour_kind behaviour;
  lab_relay_limits limits;
  pthread_t thread;
  pthread_mutex_t lock;
  pthread_cond_t change;
  atomic_int stopping;
  int lines[LINES_MOST];
  uint32_t line_count;
  uint32_t sessions;
  holding holdings[IDS_MOST];
  uint32_t holding_count;
  pairing pairings[LINES_MOST];
  record *records;
  uint32_t record_count;
  uint64_t free_at;
  uint8_t secret[32];
  uint8_t own[32];
  lab_random random;
  meeting_counts counts;
};

typedef struct {
  lab_meeting *meeting;
  int fd;
} visit;

static void lock(lab_meeting *m) { (void)pthread_mutex_lock(&m->lock); }

static void unlock(lab_meeting *m) { (void)pthread_mutex_unlock(&m->lock); }

static void count(lab_meeting *m, uint64_t *what) {
  lock(m);
  ++*what;
  unlock(m);
}

static void forget(lab_meeting *m, int fd, const uint8_t *id) {
  for (uint32_t i = m->holding_count; i-- > 0u;) {
    if (m->holdings[i].fd == fd && (id == NULL || memcmp(m->holdings[i].id, id, 32u) == 0)) {
      m->holdings[i] = m->holdings[--m->holding_count];
    }
  }
}

static void control(lab_meeting *m, int fd) {
  uint8_t message[33];

  if (net_write(fd, "O", 1u, lab_now_us() + JOIN_TIME) != 0) {
    return;
  }

  while (!atomic_load(&m->stopping) && net_read(fd, message, sizeof(message), lab_now_us() + m->limits.idle) == 0) {
    lock(m);

    if (message[0] == '+' && m->holding_count < IDS_MOST) {
      forget(m, fd, message + 1);
      memcpy(m->holdings[m->holding_count].id, message + 1, 32u);
      m->holdings[m->holding_count++].fd = fd;
      (void)pthread_cond_broadcast(&m->change);
    } else if (message[0] == '-') {
      forget(m, fd, message + 1);
    } else if (message[0] != 'P') {
      m->counts.invalid++;
    }

    unlock(m);
  }

  lock(m);
  forget(m, fd, NULL);
  unlock(m);
}

/* Returns the connection of the holder, or -1 */
static int call_holder(lab_meeting *m, const uint8_t id[32]) {
  uint8_t message[49];
  pairing *mine = NULL;
  int holder = -1;
  uint64_t deadline = lab_now_us() + ANSWER_TIME;

  lock(m);

  for (uint32_t i = 0u; holder < 0 && i < m->holding_count; ++i) {
    holder = memcmp(m->holdings[i].id, id, 32u) == 0 ? m->holdings[i].fd : -1;
  }

  for (uint32_t i = 0u; holder >= 0 && mine == NULL && i < LINES_MOST; ++i) {
    mine = m->pairings[i].used ? NULL : &m->pairings[i];
  }

  if (mine == NULL) {
    unlock(m);

    return -1;
  }

  mine->used = 1;
  mine->other = -1;
  lab_random_fill(&m->random, mine->ticket, sizeof(mine->ticket));
  message[0] = 'D';
  memcpy(message + 1, id, 32u);
  memcpy(message + 33, mine->ticket, 16u);

  int rc = net_write(holder, message, sizeof(message), lab_now_us() + LAB_SECOND);

  while (rc == 0 && mine->other < 0 && lab_now_us() < deadline && !atomic_load(&m->stopping)) {
    struct timespec until;

    (void)clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 50000000l;
    until.tv_sec += until.tv_nsec / 1000000000l;
    until.tv_nsec %= 1000000000l;
    (void)pthread_cond_timedwait(&m->change, &m->lock, &until);
  }

  int other = mine->other;

  mine->used = 0;
  unlock(m);

  return other;
}

/* What a relay does to the bytes it carries. Returns the bytes to pass on, or -1 to end. */
static long treat(lab_meeting *m, uint8_t *data, long len) {
  lock(m);

  uint32_t draw = lab_random_below(&m->random, 100u);
  uint32_t spot = lab_random_below(&m->random, (uint32_t)len);
  uint64_t now = lab_now_us();

  if (m->limits.bandwidth > 0u) {
    m->free_at = (m->free_at > now ? m->free_at : now) + (uint64_t)len * LAB_SECOND / m->limits.bandwidth;
  }

  uint64_t wait = m->free_at > now ? m->free_at - now : 0u;

  m->counts.bytes += (uint64_t)len;
  unlock(m);

  if (m->behaviour == BEHAVIOUR_SLOW) {
    wait += 100u * LAB_MS;
  }

  if (wait > 0u) {
    lab_sleep_us(wait < LAB_SECOND ? wait : LAB_SECOND);
  }

  switch (m->behaviour) {
    case BEHAVIOUR_CORRUPT:
    case BEHAVIOUR_MALFORMED:
      data[spot] ^= draw < 20u ? 1u : 0u;

      return len;

    case BEHAVIOUR_TRUNCATE:
      return draw < 10u ? (long)spot : len;

    case BEHAVIOUR_UNRELIABLE:
      return draw < 3u ? -1 : len;

    case BEHAVIOUR_SILENT:
      return 0;

    default:
      return len;
  }
}

static void join_ends(lab_meeting *m, int a, int b) {
  uint8_t *data = (uint8_t *)lab_alloc(65536u, 1u);
  uint64_t heard = lab_now_us();
  uint64_t end = m->limits.lifetime > 0u ? heard + m->limits.lifetime : UINT64_MAX;
  int open[2] = { 1, 1 };
  int going = 1;

  while (going && (open[0] || open[1]) && !atomic_load(&m->stopping) && lab_now_us() < end && lab_now_us() - heard < m->limits.idle) {
    struct pollfd f[2] = { { open[0] ? a : -1, POLLIN, 0 }, { open[1] ? b : -1, POLLIN, 0 } };

    if (poll(f, 2u, 100) <= 0) {
      continue;
    }

    for (uint32_t i = 0u; i < 2u && going; ++i) {
      if (f[i].revents != 0) {
        long n = net_read_some(f[i].fd, data, 65536u, lab_now_us());
        int to = i == 0u ? b : a;

        heard = lab_now_us();

        if (n <= 0) {
          open[i] = 0;
          net_finish(to);
        } else {
          n = treat(m, data, n);
          going = n >= 0 && net_write(to, data, (size_t)n, lab_now_us() + m->limits.idle) == 0;
        }
      }
    }
  }

  lab_free(data);
}

static void get(lab_meeting *m, int fd, const uint8_t id[32]) {
  lock(m);

  int room = m->sessions < m->limits.sessions && !(m->limits.certificate > 0u);

  m->sessions += (uint32_t)room;
  m->counts.sessions_most = m->sessions > m->counts.sessions_most ? m->sessions : m->counts.sessions_most;
  unlock(m);

  int other = room ? call_holder(m, id) : -1;

  if (other < 0) {
    count(m, &m->counts.refused);
    (void)net_write(fd, "N", 1u, lab_now_us() + JOIN_TIME);
  } else {
    count(m, &m->counts.paired);

    if (net_write(fd, "O", 1u, lab_now_us() + JOIN_TIME) == 0) {
      join_ends(m, fd, other);
    }

    net_close(other);
  }

  lock(m);
  m->sessions -= (uint32_t)room;
  unlock(m);
}

/* 1 when the connection now belongs to whoever waited for it */
static int hand_over(lab_meeting *m, int fd, const uint8_t ticket[16]) {
  int taken = 0;

  if (net_write(fd, "O", 1u, lab_now_us() + JOIN_TIME) != 0) {
    return 0;
  }

  lock(m);

  for (uint32_t i = 0u; !taken && i < LINES_MOST; ++i) {
    pairing *p = &m->pairings[i];

    if (p->used && p->other < 0 && memcmp(p->ticket, ticket, 16u) == 0) {
      p->other = fd;
      taken = 1;
    }
  }

  /* From here on another thread closes it, and its number may soon be somebody else's */
  for (uint32_t i = 0u; taken && i < LINES_MOST; ++i) {
    if (m->lines[i] == fd) {
      m->lines[i] = -1;
    }
  }

  (void)pthread_cond_broadcast(&m->change);
  unlock(m);

  return taken;
}

static void *join_one(void *arg) {
  visit *v = (visit *)arg;
  lab_meeting *m = v->meeting;
  int fd = v->fd;
  uint8_t join[WIRE_JOIN];
  int taken = 0;

  lab_free(v);

  if (net_read(fd, join, sizeof(join), lab_now_us() + JOIN_TIME) != 0 || memcmp(join, "PRL2", 4u) != 0) {
    count(m, &m->counts.invalid);
  } else {
    count(m, &m->counts.joins);

    if (join[4] == 'C') {
      control(m, fd);
    } else if (join[4] == 'G') {
      get(m, fd, join + 5);
    } else if (join[4] == 'A') {
      taken = hand_over(m, fd, join + 5);
    }
  }

  lock(m);

  for (uint32_t i = 0u; !taken && i < LINES_MOST; ++i) {
    if (m->lines[i] == fd) {
      m->lines[i] = -1;

      break;
    }
  }

  if (!taken) {
    net_close(fd);
  }

  m->line_count--;
  unlock(m);

  return NULL;
}

static void *relay_all(void *arg) {
  lab_meeting *m = (lab_meeting *)arg;

  while (!atomic_load(&m->stopping)) {
    int fd = net_accept(m->fd, lab_now_us() + 100u * LAB_MS);
    int room = 0;

    if (fd < 0) {
      lab_sleep_us(platform_cancelled() ? 10000u : 0u);

      continue;
    }

    lock(m);

    for (uint32_t i = 0u; !room && m->line_count < m->limits.connections && i < LINES_MOST; ++i) {
      if (m->lines[i] < 0) {
        m->lines[i] = fd;
        m->line_count++;
        room = 1;
      }
    }

    m->counts.refused += !room;
    unlock(m);

    visit *v = (visit *)lab_alloc(1u, sizeof(*v));
    pthread_t thread;

    v->meeting = m;
    v->fd = fd;

    if (!room || platform_thread(&thread, join_one, v) != 0) {
      net_close(fd);
      lab_free(v);
    } else {
      (void)pthread_detach(thread);
    }
  }

  return NULL;
}

/* The directory */

static void token_for(const lab_meeting *m, uint16_t port, uint8_t out[8]) {
  uint8_t digest[32];
  uint8_t text[34];

  memcpy(text, m->secret, 32u);
  text[32] = (uint8_t)(port >> 8);
  text[33] = (uint8_t)port;
  sha256_of(text, sizeof(text), digest);
  memcpy(out, digest, 8u);
}

static size_t reply_to(lab_meeting *m, const uint8_t *asked, uint16_t from, uint8_t *out) {
  static const uint8_t HERE[4] = { 127u, 0u, 0u, 1u };
  size_t at = DIRECTORY_HEAD;
  uint8_t found = 0u;
  int lies = behaviour_make(m->behaviour)->hostile;

  directory_head(out, 'R', asked + 5, m->own);
  directory_address(out + at, HERE, from);
  at += 18u;
  token_for(m, from, out + at);
  at += 8u;

  size_t counted = at++;

  for (uint32_t i = 0u; !lies && found < 16u && i < m->record_count; ++i) {
    if (memcmp(m->records[i].key, asked + DIRECTORY_HEAD, 32u) == 0) {
      out[at] = m->records[i].kind;
      directory_address(out + at + 1u, HERE, m->records[i].port);
      at += 19u;
      ++found;
    }
  }

  for (; lies && found < 16u; ++found) {
    out[at] = 0u;
    directory_address(out + at + 1u, HERE, (uint16_t)(1u + lab_random_below(&m->random, 1000u)));
    at += 19u;
  }

  out[counted] = found;
  out[at++] = 0u;

  return at;
}

static void note_record(lab_meeting *m, const uint8_t *data, uint16_t from) {
  uint8_t token[8];
  uint32_t same = 0u;
  record r;

  token_for(m, from, token);

  if (memcmp(token, data + 77, 8u) != 0) {
    m->counts.invalid++;

    return;
  }

  memcpy(r.key, data + DIRECTORY_HEAD, 32u);
  r.kind = data[85];
  r.port = (uint16_t)((uint32_t)data[86] << 8 | data[87]);

  for (uint32_t i = 0u; i < m->record_count; ++i) {
    int key = memcmp(m->records[i].key, r.key, 32u) == 0;

    if (key && m->records[i].port == r.port && m->records[i].kind == r.kind) {
      return;
    }

    same += (uint32_t)key;
  }

  if (same < 64u && m->record_count < RECORDS_MOST) {
    m->records[m->record_count++] = r;
    m->counts.records++;
  }
}

static void *directory_all(void *arg) {
  lab_meeting *m = (lab_meeting *)arg;
  uint8_t data[2048];
  uint8_t out[DIRECTORY_REPLY];

  while (!atomic_load(&m->stopping)) {
    uint16_t from = 0u;
    long n = net_udp_read(m->fd, data, sizeof(data), &from, lab_now_us() + 100u * LAB_MS);

    if (n < 0) {
      lab_sleep_us(platform_cancelled() ? 10000u : 0u);

      continue;
    }

    m->counts.joins++;

    if (m->behaviour == BEHAVIOUR_SILENT) {
      continue;
    }

    if (n == (long)DIRECTORY_FIND && memcmp(data, "PDR1F", 5u) == 0) {
      size_t len = reply_to(m, data, from, out);

      if (m->behaviour == BEHAVIOUR_MALFORMED) {
        lab_random_fill(&m->random, out + 13, len - 13u);
      }

      (void)net_udp_send(m->fd, from, out, len);
    } else if (n == (long)DIRECTORY_ANNOUNCE && memcmp(data, "PDR1A", 5u) == 0) {
      note_record(m, data, from);
    } else {
      m->counts.invalid++;
    }
  }

  return NULL;
}

static lab_meeting *meeting_new(behaviour_kind conduct, uint64_t seed, const char *purpose) {
  lab_meeting *m = (lab_meeting *)lab_alloc(1u, sizeof(*m));

  m->behaviour = conduct;
  m->random = lab_random_from(seed, purpose);
  lab_random_fill(&m->random, m->secret, sizeof(m->secret));
  lab_random_fill(&m->random, m->own, sizeof(m->own));
  (void)pthread_mutex_init(&m->lock, NULL);
  (void)pthread_cond_init(&m->change, NULL);

  for (uint32_t i = 0u; i < LINES_MOST; ++i) {
    m->lines[i] = -1;
  }

  return m;
}

lab_meeting *relay_start(const lab_relay_limits *limits, behaviour_kind conduct, uint16_t port, uint64_t seed) {
  lab_meeting *m = meeting_new(conduct, seed, "relay");

  m->is_relay = 1;
  m->limits = *limits;
  m->limits.idle = limits->idle > 0u ? limits->idle : 60u * LAB_SECOND;
  m->fd = net_listen(port, &m->port);

  if (m->fd < 0 || platform_thread(&m->thread, relay_all, m) != 0) {
    lab_die("a relay of the laboratory cannot listen");
  }

  return m;
}

lab_meeting *directory_start(behaviour_kind conduct, uint16_t port, uint64_t seed) {
  lab_meeting *m = meeting_new(conduct, seed, "directory");

  m->records = (record *)lab_alloc(RECORDS_MOST, sizeof(record));
  m->fd = net_udp(port, &m->port);

  if (m->fd < 0 || platform_thread(&m->thread, directory_all, m) != 0) {
    lab_die("a directory of the laboratory cannot listen");
  }

  return m;
}

uint16_t meeting_port(const lab_meeting *m) { return m->port; }

meeting_counts meeting_stop(lab_meeting *m) {
  uint32_t left = 1u;

  atomic_store(&m->stopping, 1);
  (void)pthread_join(m->thread, NULL);
  net_close(m->fd);

  while (left > 0u) {
    lock(m);
    left = m->line_count;

    for (uint32_t i = 0u; i < LINES_MOST; ++i) {
      if (m->lines[i] >= 0) {
        net_abort(m->lines[i]);
      }
    }

    (void)pthread_cond_broadcast(&m->change);
    unlock(m);
    lab_sleep_us(left > 0u ? 2000u : 0u);
  }

  meeting_counts counts = m->counts;

  (void)pthread_mutex_destroy(&m->lock);
  (void)pthread_cond_destroy(&m->change);
  lab_free(m->records);
  lab_free(m);

  return counts;
}
