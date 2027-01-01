/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The life of simulated participants: finding, connecting, asking, checking,
 * keeping, and beginning again after a failure.
 */
#include "world.h"

#include <string.h>

#define RETRY_FIRST (250u * LAB_MS)
#define RETRY_DOUBLES 6u
#define LOOK_FIRST LAB_SECOND
#define LOOK_AGAIN (10u * LAB_SECOND)
#define TICK LAB_SECOND
#define STALE (2u * LAB_SECOND)
#define DISK_AGAIN LAB_SECOND
#define ASK_BYTES (64u + FRAME_BYTES)
#define PERSIST_EXPIRES 1u
#define EVENTS_WAITING (1u << 24) /* Most events that may wait at once */

void world_note(world *w, const char *kind, uint32_t who, uint32_t other, uint64_t value, uint8_t severity) {
  trace_event(w->trace, w->now, kind, who, other, value, severity);
}

void world_later(world *w, uint64_t after, event_kind kind, uint32_t a, uint32_t block) {
  sim_event e = { .at = w->now + after, .kind = (uint8_t)kind, .a = a, .block = block, .turn = a < w->node_count ? w->nodes[a].turn : 0u };

  queue_push(&w->queue, e);
}

static int has_defect(const world *w, uint32_t node, defect_kind defect) { return (int)(group_of(w, node)->defects >> defect & 1u); }

static const lab_link *line_between(const world *w, uint32_t from, uint32_t to) {
  const sim_node *a = &w->nodes[from];
  const sim_node *b = &w->nodes[to];

  if (w->scenario->topology.kind == TOPOLOGY_REGIONS && a->region != b->region) {
    return &PROFILES[4].link; /* Between regions, whatever the groups say */
  }

  return &w->lines[a->group][b->group];
}

static int apart(const world *w, uint32_t from, uint32_t to) { return w->apart[w->nodes[from].group][w->nodes[to].group]; }

/* Sends one message over the line between two participants */
static transit send_over(world *w, uint32_t from, uint32_t to, line_state *line, uint64_t at, uint64_t bytes, uint64_t *sender_free, uint64_t rate, int reliable) {
  static const lab_link NOTHING = { .mtu = 1500u, .down = 1 };

  return line_send(apart(w, from, to) ? &NOTHING : line_between(w, from, to), line, at, bytes, sender_free, rate, reliable, &w->line_random, &w->line_counts);
}

/* Books the receiver's own line for a message that arrived. Returns 1 when it is read later. */
static int still_reading(world *w, uint32_t who, const sim_event *e) {
  uint64_t rate = group_of(w, who)->download;
  sim_node *n = &w->nodes[who];
  sim_event later = *e;

  if (rate == 0u || (e->flags & FLAG_READ) != 0u) {
    return 0;
  }

  n->down_free = (w->now > n->down_free ? w->now : n->down_free) + e->bytes * LAB_SECOND / rate;
  later.at = n->down_free;
  later.flags |= FLAG_READ;
  queue_push(&w->queue, later);

  return 1;
}

static void hold(sim_node *n, uint32_t c) {
  if (n->held_count == n->held_cap) {
    n->held_cap = n->held_cap > 0u ? n->held_cap * 2u : 8u;
    n->held = (uint32_t *)lab_grow(n->held, n->held_cap, sizeof(uint32_t));
  }

  n->held[n->held_count++] = c;
}

static void let_go(sim_node *n, uint32_t c) {
  for (uint32_t i = 0u; i < n->held_count; ++i) {
    if (n->held[i] == c) {
      n->held[i] = n->held[--n->held_count];

      return;
    }
  }
}

static uint32_t other_side(const connection *c, uint32_t who) { return c->a == who ? c->b : c->a; }

static void close_line(world *w, uint32_t index, int strike);

/* One message along a connection, over the relay when there is one */
static void say(world *w, uint32_t index, int back, message_kind message, uint16_t flags, uint32_t block, uint32_t bytes) {
  connection *c = &w->connections[index];
  uint32_t from = back ? c->b : c->a;
  uint32_t to = c->relay != NOBODY ? c->relay : back ? c->a : c->b;
  uint32_t count = c->sent[back]++;

  if ((flags & FLAG_REPLAY) != 0u && c->answered[back]) {
    count = c->last_block[back];
    c->sent[back]--;
  }

  flags = (uint16_t)(flags & (uint16_t)~FLAG_REPLAY);

  sim_event e = { .kind = c->relay != NOBODY ? EVENT_HOP : EVENT_MESSAGE, .message = (uint8_t)message, .flags = (uint16_t)(flags | (back ? FLAG_BACK : 0u)),
                  .a = index, .turn = c->turn, .block = block, .bytes = bytes, .count = count };
  transit t = send_over(w, from, to, &c->lines[back], w->now, bytes, &w->nodes[from].up_free, group_of(w, from)->upload, 1);

  if (t.lost) {
    return;
  }

  e.at = t.arrives;

  if (t.broken) {
    e.message = MESSAGE_CLOSE;
  }

  e.flags |= t.damaged ? FLAG_DAMAGED : 0u;
  queue_push(&w->queue, e);

  if (t.twice) {
    queue_push(&w->queue, e);
  }
}

/* Tells the other side of the end of a connection, in order with the messages before it */
static void tell_end(world *w, uint32_t index, int back) {
  const connection *c = &w->connections[index];
  uint32_t from = back ? c->b : c->a;
  uint32_t to = back ? c->a : c->b;

  int passes = c->relay == NOBODY ? !apart(w, from, to) : !apart(w, from, c->relay) && !apart(w, c->relay, to);

  if (passes) {
    uint64_t takes = c->relay == NOBODY ? line_between(w, from, to)->latency : line_between(w, from, c->relay)->latency + line_between(w, c->relay, to)->latency;
    const line_state *last = &c->lines[c->relay == NOBODY ? back : 2 + back];
    sim_event e = { .at = w->now + takes > last->last_at ? w->now + takes : last->last_at, .kind = EVENT_MESSAGE, .message = MESSAGE_CLOSE, .flags = back ? FLAG_BACK : 0u, .a = index, .turn = c->turn };

    queue_push(&w->queue, e);
  }
}

static uint64_t *map_of(world *w, uint32_t index) { return w->connection_bits + (size_t)index * 2u * w->words; }

static uint64_t *mine_of(world *w, uint32_t index) { return map_of(w, index) + w->words; }

static uint32_t open_line(world *w, uint32_t a, uint32_t b, uint32_t relay, uint32_t known_at) {
  uint32_t index;

  if (w->free_count > 0u) {
    index = w->free_connections[--w->free_count];
  } else {
    if (w->connection_count == w->connection_cap) {
      w->connection_cap = w->connection_cap > 0u ? w->connection_cap * 2u : 256u;
      w->connections = (connection *)lab_grow(w->connections, w->connection_cap, sizeof(connection));
      w->free_connections = (uint32_t *)lab_grow(w->free_connections, w->connection_cap, sizeof(uint32_t));
      w->connection_bits = (uint64_t *)lab_grow(w->connection_bits, (size_t)w->connection_cap * 2u * w->words, sizeof(uint64_t));
    }

    index = w->connection_count++;
  }

  connection *c = &w->connections[index];
  uint32_t turn = c->turn + 1u;

  memset(c, 0, sizeof(*c));
  memset(map_of(w, index), 0, 2u * w->words * sizeof(uint64_t));
  c->turn = turn;
  c->state = LINE_OPENING;
  c->a = a;
  c->b = b;
  c->relay = relay;
  c->known_at = known_at;
  c->window = w->scenario->limits.window;
  c->progress_at = w->now;
  hold(&w->nodes[a], index);
  hold(&w->nodes[b], index);

  if (relay != NOBODY) {
    hold(&w->nodes[relay], index);
  }

  w->counts.connects++;

  return index;
}

static void watch(world *w, uint32_t index, uint64_t after) {
  sim_event e = { .at = w->now + after, .kind = EVENT_WATCH, .a = index, .turn = w->connections[index].turn };

  queue_push(&w->queue, e);
}

static uint32_t pick_relay(world *w, uint32_t who) {
  for (uint32_t i = 0u; i < w->relay_count; ++i) {
    uint32_t relay = w->relays[(who + w->nodes[who].relay_turn + i) % w->relay_count];

    if (w->nodes[relay].state == NODE_LIVE || i + 1u == w->relay_count) {
      return relay; /* The last one is tried in any state */
    }
  }

  return NOBODY;
}

static int is_finished(const world *w, uint32_t who) { return w->nodes[who].have_count == w->blocks && w->scenario->updates == 0u; }

void world_connect(world *w, uint32_t who) {
  sim_node *n = &w->nodes[who];
  uint64_t soonest = UINT64_MAX;
  uint32_t first = lab_random_below(&w->choice_random, n->known_count);

  if (n->state != NODE_LIVE || is_finished(w, who) || (group_of(w, who)->roles & ROLES_FETCHING) == 0u) {
    return;
  }

  for (uint32_t i = 0u; i < n->known_count && n->outgoing < w->scenario->limits.connections; ++i) {
    uint32_t at = (first + i) % n->known_count;
    acquaintance *k = &n->known[at];

    if (k->banned || k->connected) {
      continue;
    }

    if (k->retry_at > w->now) {
      soonest = k->retry_at < soonest ? k->retry_at : soonest;
      continue;
    }

    topology_kind shape = w->scenario->topology.kind;
    int relayed = group_of(w, k->who)->hidden || shape == TOPOLOGY_RELAY || shape == TOPOLOGY_MULTI_RELAY;
    uint32_t relay = relayed ? pick_relay(w, who) : NOBODY;

    if (relayed && relay == NOBODY) {
      continue;
    }

    k->connected = 1u;
    n->outgoing++;

    uint32_t index = open_line(w, who, k->who, relay, at);

    say(w, index, 0, MESSAGE_OPEN, 0u, 0u, 40u);
    watch(w, index, w->scenario->limits.handshake_timeout);
  }

  if (soonest != UINT64_MAX && (n->retry_at <= w->now || soonest < n->retry_at)) {
    n->retry_at = soonest;
    world_later(w, soonest - w->now, EVENT_CONNECT, who, 0u);
  }
}

void world_know(world *w, uint32_t who, uint32_t other) {
  sim_node *n = &w->nodes[who];

  if (who == other) {
    return;
  }

  for (uint32_t i = 0u; i < n->known_count; ++i) {
    if (n->known[i].who == other) {
      return;
    }
  }

  if (n->known_count == n->known_cap) {
    n->known_cap = n->known_cap > 0u ? n->known_cap * 2u : 8u;
    n->known = (acquaintance *)lab_grow(n->known, n->known_cap, sizeof(acquaintance));
  }

  n->known[n->known_count++] = (acquaintance){ .who = other };
}

/* Blocks asked on a line that ends may be asked elsewhere, unless another line still waits for them */
static void give_back(world *w, uint32_t index) {
  const connection *c = &w->connections[index];
  sim_node *a = &w->nodes[c->a];
  uint64_t *mine = mine_of(w, index);

  for (uint32_t word = 0u; word < w->words; ++word) {
    uint64_t bits = mine[word];

    for (uint32_t i = 0u; bits != 0u && i < a->held_count; ++i) {
      if (a->held[i] != index && w->connections[a->held[i]].a == c->a) {
        bits &= ~mine_of(w, a->held[i])[word];
      }
    }

    a->asked[word] &= ~bits;
  }
}

static void close_line(world *w, uint32_t index, int strike) {
  connection *c = &w->connections[index];
  sim_node *a = &w->nodes[c->a];
  acquaintance *k = &a->known[c->known_at];

  if (c->state == LINE_FREE) {
    return;
  }

  give_back(w, index);
  let_go(a, index);
  let_go(&w->nodes[c->b], index);

  if (c->relay != NOBODY) {
    sim_node *relay = &w->nodes[c->relay];

    let_go(relay, index);
    relay->sessions -= c->admitted;
  }

  w->nodes[c->b].inbound -= c->counted;
  a->outgoing--;
  k->connected = 0u;
  k->strikes = strike ? k->strikes + 1u : k->strikes;

  if (strike && c->relay != NOBODY) {
    a->relay_turn++; /* Another operator next time */
  }

  k->retry_at = w->now + (RETRY_FIRST << (k->strikes < RETRY_DOUBLES ? k->strikes : RETRY_DOUBLES)) + lab_random_span(&w->choice_random, RETRY_FIRST);
  w->counts.disconnects++;
  c->state = LINE_FREE;
  c->turn++;
  w->free_connections[w->free_count++] = index;
  world_connect(w, c->a);
}

/* The block that the fewest connected sources hold, by chance among equals, or NOBODY */
static uint32_t choose_rarest(world *w, uint32_t index, int also_asked) {
  const sim_node *a = &w->nodes[w->connections[index].a];
  const uint64_t *map = map_of(w, index);
  const uint64_t *mine = mine_of(w, index);
  uint32_t best = NOBODY;
  uint32_t least = UINT32_MAX;
  uint32_t equals = 0u;

  for (uint32_t word = 0u; word < w->words; ++word) {
    uint64_t open = map[word] & ~a->have[word] & ~mine[word] & (also_asked ? ~0ull : ~a->asked[word]);

    for (; open != 0u; open &= open - 1u) {
      uint32_t block = word * 64u + (uint32_t)__builtin_ctzll(open);
      uint32_t copies = 0u;

      for (uint32_t j = 0u; j < a->held_count; ++j) {
        copies += (uint32_t)bit_get(map_of(w, a->held[j]), block);
      }

      if (copies > least) {
        continue;
      }

      equals = copies < least ? 1u : equals + 1u;
      least = copies;

      if (equals == 1u || lab_random_below(&w->choice_random, equals) == 0u) {
        best = block;
      }
    }
  }

  return best;
}

/* Which block to ask for next, or NOBODY */
static uint32_t choose_block(world *w, uint32_t index, int also_asked) {
  const sim_node *a = &w->nodes[w->connections[index].a];
  const uint64_t *map = map_of(w, index);
  const uint64_t *mine = mine_of(w, index);

  if (w->scenario->order == ORDER_RAREST) {
    return choose_rarest(w, index, also_asked);
  }

  int by_chance = w->scenario->order == ORDER_RANDOM;
  uint32_t start = by_chance ? lab_random_below(&w->choice_random, w->words) : 0u;

  for (uint32_t i = 0u; i < w->words; ++i) {
    uint32_t word = (start + i) % w->words;
    uint64_t open = map[word] & ~a->have[word] & ~mine[word] & (also_asked ? ~0ull : ~a->asked[word]);

    if (open == 0u) {
      continue;
    }

    if (by_chance) {
      uint32_t by = lab_random_below(&w->choice_random, 64u);
      uint64_t upper = open >> by << by;

      open = upper != 0u ? upper : open;
    }

    return word * 64u + (uint32_t)__builtin_ctzll(open);
  }

  return NOBODY;
}

static void ask(world *w, uint32_t index, int also_asked) {
  connection *c = &w->connections[index];
  sim_node *a = &w->nodes[c->a];

  if (c->state != LINE_OPEN || !c->mapped || a->disk_full || a->denied) {
    return;
  }

  while (c->in_flight < c->window) {
    uint32_t block = choose_block(w, index, also_asked);

    if (block == NOBODY) {
      return;
    }

    if (c->in_flight == 0u) {
      c->progress_at = w->now;
    }

    bit_set(a->asked, block);
    bit_set(mine_of(w, index), block);
    c->in_flight++;
    say(w, index, 0, MESSAGE_GET, 0u, block, ASK_BYTES);
  }
}

static void ask_all(world *w, uint32_t who) {
  const sim_node *n = &w->nodes[who];

  for (uint32_t i = 0u; i < n->held_count; ++i) {
    if (w->connections[n->held[i]].a == who) {
      ask(w, n->held[i], 0);
    }
  }
}

void world_drop_block(world *w, uint32_t who, uint32_t block) {
  sim_node *n = &w->nodes[who];

  if (bit_get(n->have, block)) {
    n->wrong_count -= (uint32_t)bit_get(n->wrong, block);
    bit_clear(n->have, block);
    bit_clear(n->asked, block);
    bit_clear(n->wrong, block);
    bit_clear(n->safe, block);
    n->have_count--;

    if (n->done_at != 0u && n->wants) {
      n->done_at = 0u;
      w->waiting++;
    }
  }
}

/* A block that a cache drops is not fetched again */
static void evict(world *w, uint32_t who, uint32_t block) {
  world_drop_block(w, who, block);
  bit_set(w->nodes[who].asked, block);
  w->counts.evicted++;
}

/* Reads everything back and forgets what is not what it should be */
static uint32_t verify_disk(world *w, uint32_t who) {
  sim_node *n = &w->nodes[who];
  uint32_t found = 0u;

  for (uint32_t b = 0u; n->wrong_count > 0u && b < w->blocks; ++b) {
    if (bit_get(n->wrong, b)) {
      world_drop_block(w, who, b);
      ++found;
    }
  }

  w->counts.torn += found;

  return found;
}

static void close_finished(world *w, uint32_t who) {
  sim_node *n = &w->nodes[who];

  for (uint32_t i = n->held_count; i-- > 0u;) {
    if (i < n->held_count && w->connections[n->held[i]].a == who && w->scenario->updates == 0u) {
      tell_end(w, n->held[i], 0);
      close_line(w, n->held[i], 0);
    }
  }
}

static void check_done(world *w, uint32_t who) {
  sim_node *n = &w->nodes[who];

  if (n->have_count != w->blocks || n->done_at != 0u) {
    return;
  }

  if (n->wrong_count > 0u && !has_defect(w, who, DEFECT_TRUST_DISK) && !has_defect(w, who, DEFECT_NO_VERIFY)) {
    (void)verify_disk(w, who);
    ask_all(w, who);

    return;
  }

  n->done_at = w->now;
  w->waiting -= n->wants;
  w->counts.completions += n->wants;
  w->counts.false_completions += n->wants && n->wrong_count > 0u;
  world_note(w, "transfer.complete", who, TRACE_NOBODY, n->have_count, n->wrong_count > 0u ? 2u : 0u);
  close_finished(w, who);
}

static void keep_block(world *w, uint32_t who, uint32_t block, int forged) {
  const lab_storage *disk = &group_of(w, who)->storage;
  sim_node *n = &w->nodes[who];

  if (bit_get(n->have, block)) {
    w->counts.blocks_repeated++;

    return;
  }

  bit_set(n->have, block);
  n->have_count++;
  n->first_at = n->first_at == 0u ? w->now : n->first_at;

  if (forged || lab_random_chance(&w->disk_random, disk->partial_write)) {
    bit_set(n->wrong, block);
    n->wrong_count++;
  }

  if (disk->persist_delay == 0u) {
    bit_set(n->safe, block);
  } else {
    world_later(w, disk->persist_delay, EVENT_PERSIST, who, block);
  }

  if (HAS_ROLE(group_of(w, who)->roles, ROLE_CACHE)) {
    if (disk->cache_life > 0u) {
      sim_event e = { .at = w->now + disk->cache_life, .kind = EVENT_PERSIST, .flags = PERSIST_EXPIRES, .a = who, .block = block, .turn = n->turn };

      queue_push(&w->queue, e);
    }

    while (disk->cache_blocks > 0u && n->have_count > disk->cache_blocks) {
      uint32_t old = lab_random_below(&w->disk_random, w->blocks);

      if (old != block && bit_get(n->have, old)) {
        evict(w, who, old);
      }
    }
  }

  check_done(w, who);
}

static void store_block(world *w, uint32_t who, uint32_t block, int forged) {
  const lab_storage *disk = &group_of(w, who)->storage;
  sim_node *n = &w->nodes[who];
  int full = disk->capacity > 0u && (uint64_t)(n->have_count + 1u) * w->scenario->block_bytes > disk->capacity;

  if (n->denied || disk->denied || n->disk_full || full || lab_random_chance(&w->disk_random, disk->write_fail)) {
    w->counts.write_failures++;
    n->disk_full |= (uint8_t)full;
    world_note(w, "storage.write_failed", who, TRACE_NOBODY, block, 1u);
    world_later(w, DISK_AGAIN, EVENT_ASK_AGAIN, who, block);

    return;
  }

  if (disk->write_delay > 0u) {
    sim_event e = { .at = w->now + disk->write_delay, .kind = EVENT_WRITTEN, .flags = forged ? FLAG_FORGED : 0u, .a = who, .block = block, .turn = n->turn };

    queue_push(&w->queue, e);
  } else {
    keep_block(w, who, block, forged);
  }
}

/* What somebody answers to a request for a block */
static void answer_get(world *w, uint32_t index, uint32_t block) {
  const connection *c = &w->connections[index];
  uint32_t who = c->b;
  sim_node *n = &w->nodes[who];
  const lab_storage *disk = &group_of(w, who)->storage;
  answer_plan plan = { 0 };

  if (bit_get(n->have, block) && lab_random_chance(&w->disk_random, disk->rot) && !bit_get(n->wrong, block)) {
    bit_set(n->wrong, block);
    n->wrong_count++;
  }

  if (!bit_get(n->have, block) || lab_random_chance(&w->disk_random, disk->read_fail)) {
    plan.flags = FLAG_EMPTY;
    w->counts.read_failures += (uint64_t)bit_get(n->have, block);
  } else if (bit_get(n->wrong, block)) {
    /* An honest peer checks what it reads before it serves it */
    plan.flags = has_defect(w, who, DEFECT_TRUST_DISK) || has_defect(w, who, DEFECT_NO_VERIFY) ? FLAG_FORGED : FLAG_EMPTY;

    if (plan.flags == FLAG_EMPTY) {
      world_drop_block(w, who, block);
      world_connect(w, who);
    }
  }

  plan.delay = disk->read_delay;

  const behaviour *acts = behaviour_make(group_of(w, who)->behaviour);

  if (acts->answer != NULL && lab_random_chance(&w->behaviour_random, group_of(w, who)->misbehaves)) {
    acts->answer(w, who, block, &plan);
  }

  if (plan.closes) {
    tell_end(w, index, 1);

    return;
  }

  if (plan.silent) {
    return;
  }

  if (plan.delay > 0u) {
    uint64_t *busy = &n->up_free;

    *busy = (*busy > w->now ? *busy : w->now) + plan.delay;
  }

  uint32_t bytes = (plan.flags & FLAG_EMPTY) != 0u ? FRAME_BYTES : (uint32_t)w->scenario->block_bytes + FRAME_BYTES;

  if ((plan.flags & FLAG_SHORT) != 0u && bytes > FRAME_BYTES + 1u) {
    bytes = FRAME_BYTES + (bytes - FRAME_BYTES) / 2u;
  }

  if (bytes > FRAME_BYTES) {
    int origin = HAS_ROLE(group_of(w, who)->roles, ROLE_PRODUCER);

    w->counts.origin_bytes += origin ? w->scenario->block_bytes : 0u;
    w->counts.peer_bytes += origin ? 0u : w->scenario->block_bytes;
    w->counts.relay_bytes += c->relay != NOBODY ? w->scenario->block_bytes : 0u;
  }

  say(w, index, 1, MESSAGE_BLOCK, plan.flags, block, bytes);

  if ((plan.flags & FLAG_EMPTY) == 0u) {
    w->connections[index].answered[1] = 1u;
    w->connections[index].last_block[1] = w->connections[index].sent[1] - 1u;
  }
}

/* A message that the state of the connection does not allow ends it */
static void break_line(world *w, uint32_t index, uint32_t who, int strike, const char *kind) {
  const connection *c = &w->connections[index];

  world_note(w, kind, who, other_side(c, who), 0u, 1u);

  if (who == c->a) {
    tell_end(w, index, 0);
    close_line(w, index, strike);
  } else {
    tell_end(w, index, 1);
  }
}

static void hear_block(world *w, uint32_t index, const sim_event *e) {
  connection *c = &w->connections[index];
  uint32_t who = c->a;
  uint32_t from = c->b;
  sim_node *a = &w->nodes[who];
  uint64_t *mine = mine_of(w, index);

  if (!bit_get(mine, e->block)) {
    w->counts.invalid_messages++;
    break_line(w, index, who, 1, "protocol.unasked");

    return;
  }

  bit_clear(mine, e->block);
  c->in_flight--;
  c->progress_at = w->now;

  if ((e->flags & FLAG_EMPTY) != 0u) {
    w->counts.empty_answers++;
    bit_clear(map_of(w, index), e->block);
    bit_clear(a->asked, e->block);
    ask(w, index, 0);

    return;
  }

  w->counts.block_bytes += w->scenario->block_bytes;

  uint16_t wrong = (uint16_t)(e->flags & (FLAG_FORGED | FLAG_OTHER | FLAG_SHORT));
  uint32_t full = (uint32_t)w->scenario->block_bytes + FRAME_BYTES;

  if (e->bytes != full) {
    wrong |= FLAG_SHORT;
  }

  if (wrong != 0u && !has_defect(w, who, DEFECT_NO_VERIFY)) {
    w->counts.forged_refused++;
    world_note(w, (wrong & FLAG_SHORT) != 0u ? "integrity.short" : (wrong & FLAG_OTHER) != 0u ? "integrity.other" : "integrity.refused", who, from, e->block, 1u);
    bit_clear(a->asked, e->block);
    a->known[c->known_at].banned = 1u;
    tell_end(w, index, 0);
    close_line(w, index, 1);
    ask_all(w, who);

    return;
  }

  if (wrong != 0u) {
    w->counts.forged_accepted++;
    world_note(w, "integrity.violated", who, from, e->block, 2u);
  } else {
    w->counts.verified++;
  }

  a->known[c->known_at].strikes = 0u;

  uint32_t turn = c->turn;

  store_block(w, who, e->block, wrong != 0u);

  if (w->connections[index].turn == turn) {
    ask(w, index, 0);
  }
}

static void spread_update(world *w, uint32_t who, uint32_t update, uint32_t but) {
  const sim_node *n = &w->nodes[who];

  for (uint32_t i = 0u; i < n->held_count; ++i) {
    const connection *c = &w->connections[n->held[i]];

    if (c->state == LINE_OPEN && (c->a == who || c->b == who) && n->held[i] != but) {
      say(w, n->held[i], c->b == who, MESSAGE_UPDATE, 0u, update, 128u + FRAME_BYTES);
    }
  }
}

static void tell_updates(world *w, uint32_t index, int back) {
  const connection *c = &w->connections[index];
  const sim_node *n = &w->nodes[back ? c->b : c->a];

  for (uint32_t i = 0u; i < w->scenario->updates; ++i) {
    if (bit_get(n->updates, i)) {
      say(w, index, back, MESSAGE_UPDATE, 0u, i, 128u + FRAME_BYTES);
    }
  }
}

static void hear_update(world *w, uint32_t index, uint32_t who, uint32_t update) {
  if (bit_get(w->nodes[who].updates, update)) {
    w->counts.repeats_ignored++;

    if (has_defect(w, who, DEFECT_KEEP_REPEATS)) {
      w->counts.repeats_applied++;
      w->counts.invalid_transitions++;
      world_note(w, "update.applied_twice", who, TRACE_NOBODY, update, 2u);
    }

    return;
  }

  bit_set(w->nodes[who].updates, update);
  spread_update(w, who, update, index);
}

/* The one who was called */
static void hear_as_server(world *w, uint32_t index, const sim_event *e) {
  connection *c = &w->connections[index];
  sim_node *b = &w->nodes[c->b];
  const behaviour *acts = behaviour_make(group_of(w, c->b)->behaviour);

  if (!c->authorized && e->message != MESSAGE_OPEN && e->message != MESSAGE_HELLO) {
    w->counts.invalid_messages++;
    break_line(w, index, c->b, 0, "protocol.too_early");

    return;
  }

  switch ((message_kind)e->message) {
    case MESSAGE_OPEN:
      if (b->inbound >= w->scenario->limits.inbound && !has_defect(w, c->b, DEFECT_NO_LIMITS)) {
        w->counts.refusals++;
        say(w, index, 1, MESSAGE_REFUSE, 0u, 0u, 40u);

        return;
      }

      b->inbound++;
      c->counted = 1u;

      if (b->inbound > w->scenario->limits.inbound) {
        w->counts.limit_violations++;
        world_note(w, "limit.exceeded", c->b, c->a, b->inbound, 2u);
      }

      w->counts.inbound_most = b->inbound > w->counts.inbound_most ? b->inbound : w->counts.inbound_most;
      say(w, index, 1, MESSAGE_ACCEPT, 0u, 0u, 40u);

      return;

    case MESSAGE_HELLO:
      if ((e->flags & FLAG_NO_PROOF) != 0u) {
        w->counts.authentication_failures++;

        if (!has_defect(w, c->b, DEFECT_NO_AUTH)) {
          break_line(w, index, c->b, 0, "authentication.refused");

          return;
        }
      }

      c->authorized = 1u;
      say(w, index, 1, MESSAGE_WELCOME, 0u, 0u, HELLO_BYTES);

      if (w->scenario->updates > 0u) {
        tell_updates(w, index, 1);
      }

      return;

    case MESSAGE_MAP:
      if (acts->answer != NULL && acts->claims_none) {
        return;
      }

      say(w, index, 1, MESSAGE_MAP_ANSWER, acts->claims_all ? FLAG_LEAKED : 0u, 0u, w->blocks / 8u + 1u + FRAME_BYTES);

      return;

    case MESSAGE_GET: answer_get(w, index, e->block); return;

    case MESSAGE_FOREIGN:
      /* A session serves the object whose link was proven and denies the rest */
      if (has_defect(w, c->b, DEFECT_NO_AUTH)) {
        w->counts.foreign_served++;
        world_note(w, "authorization.violated", c->b, c->a, 0u, 2u);
      } else {
        w->counts.foreign_refused++;
      }

      say(w, index, 1, MESSAGE_FOREIGN_ANSWER, FLAG_EMPTY, 0u, FRAME_BYTES);

      return;

    case MESSAGE_UPDATE: hear_update(w, index, c->b, e->block); return;

    default: return;
  }
}

/* The one who called */
static void hear_as_client(world *w, uint32_t index, const sim_event *e) {
  connection *c = &w->connections[index];
  sim_node *a = &w->nodes[c->a];
  const lab_group *g = group_of(w, c->a);

  switch ((message_kind)e->message) {
    case MESSAGE_ACCEPT:
      if (g->behaviour == BEHAVIOUR_FLOOD) {
        return; /* Holds the place and says nothing */
      }

      c->state = LINE_GREETING;
      say(w, index, 0, MESSAGE_HELLO, g->no_link || g->behaviour == BEHAVIOUR_INTRUDER ? FLAG_NO_PROOF : 0u, 0u, HELLO_BYTES);

      return;

    case MESSAGE_REFUSE: close_line(w, index, 1); return;

    case MESSAGE_WELCOME:
      c->state = LINE_OPEN;
      c->progress_at = w->now;

      if (g->no_link || g->behaviour == BEHAVIOUR_INTRUDER) {
        w->counts.foreign_served++; /* Let in without the link */
        world_note(w, "authorization.violated", c->b, c->a, 0u, 2u);
      }

      if (g->behaviour == BEHAVIOUR_COMPROMISED) {
        say(w, index, 0, MESSAGE_FOREIGN, 0u, 0u, ASK_BYTES);
      }

      say(w, index, 0, MESSAGE_MAP, 0u, 0u, ASK_BYTES);

      if (w->scenario->updates > 0u) {
        tell_updates(w, index, 0);
      }

      watch(w, index, TICK);

      return;

    case MESSAGE_MAP_ANSWER:
      c->mapped = 1u;
      c->progress_at = w->now;

      if ((e->flags & FLAG_LEAKED) != 0u) {
        memset(map_of(w, index), 0xff, w->words * sizeof(uint64_t));

        if (w->blocks % 64u != 0u) {
          map_of(w, index)[w->words - 1u] = (1ull << (w->blocks % 64u)) - 1u;
        }
      } else {
        memcpy(map_of(w, index), w->nodes[c->b].have, w->words * sizeof(uint64_t));
      }

      if (a->have_count < w->blocks) {
        ask(w, index, 0);
      }

      return;

    case MESSAGE_BLOCK: hear_block(w, index, e); return;

    case MESSAGE_UPDATE: hear_update(w, index, c->a, e->block); return;

    default: return;
  }
}

static void hear(world *w, const sim_event *e) {
  if (w->connections[e->a].turn != e->turn || w->connections[e->a].state == LINE_FREE) {
    return;
  }

  connection *c = &w->connections[e->a];
  int back = (e->flags & FLAG_BACK) != 0u;
  uint32_t who = back ? c->a : c->b;

  if (still_reading(w, who, e)) {
    return;
  }

  if (e->message == MESSAGE_CLOSE) {
    close_line(w, e->a, back || c->state != LINE_OPEN);

    return;
  }

  if (w->nodes[who].state != NODE_LIVE) {
    return;
  }

  if ((e->flags & (FLAG_DAMAGED | FLAG_MALFORMED)) != 0u || e->count != c->heard[back]) {
    /* The seal of a frame covers its content and its place in the order */
    w->counts.invalid_messages++;
    break_line(w, e->a, who, 1, e->count != c->heard[back] ? "protocol.out_of_order" : "protocol.not_opened");

    return;
  }

  c->heard[back]++;

  if (back) {
    hear_as_client(w, e->a, e);
  } else {
    hear_as_server(w, e->a, e);
  }
}

/* A message has reached the relay, which passes it on, holds it back, or ends the session */
static void hop(world *w, const sim_event *e) {
  if (w->connections[e->a].turn != e->turn || w->connections[e->a].state == LINE_FREE) {
    return;
  }

  connection *c = &w->connections[e->a];
  sim_node *relay = &w->nodes[c->relay];
  const lab_group *g = group_of(w, c->relay);
  const lab_relay_limits *limits = &g->relay;
  int back = (e->flags & FLAG_BACK) != 0u;
  uint32_t to = back ? c->a : c->b;

  if (still_reading(w, c->relay, e)) {
    return;
  }

  if (relay->state != NODE_LIVE || e->message == MESSAGE_CLOSE) {
    close_line(w, e->a, 1);

    return;
  }

  if (!c->admitted) {
    uint32_t from_host = 0u;

    for (uint32_t i = 0u; i < relay->held_count; ++i) {
      from_host += w->connections[relay->held[i]].a == c->a;
    }

    int expired = relay->certificate_expired || (limits->certificate > 0u && w->now >= limits->certificate);
    int full = relay->sessions >= limits->sessions || relay->sessions * 2u + 2u > limits->connections || from_host > limits->host_connections;

    if (relay->draining || expired || (full && !has_defect(w, c->relay, DEFECT_NO_LIMITS))) {
      w->counts.relay_refused++;
      world_note(w, "relay.refused", c->relay, c->a, relay->sessions, 0u);
      close_line(w, e->a, 1);

      return;
    }

    c->admitted = 1u;
    relay->sessions++;

    if (relay->sessions > limits->sessions) {
      w->counts.limit_violations++;
      world_note(w, "limit.exceeded", c->relay, c->a, relay->sessions, 2u);
    }

    w->counts.relay_most_sessions = relay->sessions > w->counts.relay_most_sessions ? relay->sessions : w->counts.relay_most_sessions;

    if (limits->lifetime > 0u) {
      sim_event end = { .at = w->now + limits->lifetime, .kind = EVENT_LIFETIME, .a = e->a, .turn = c->turn };

      queue_push(&w->queue, end);
    }
  }

  uint64_t rate = limits->bandwidth;
  uint64_t waiting = rate > 0u && relay->relay_free > w->now ? (relay->relay_free - w->now) * rate / LAB_SECOND : 0u;

  w->counts.relay_most_queue = waiting > w->counts.relay_most_queue ? waiting : w->counts.relay_most_queue;

  if ((limits->request > 0u && e->bytes > limits->request) || (limits->queue > 0u && waiting > limits->queue)) {
    w->counts.relay_refused++;
    world_note(w, "relay.overloaded", c->relay, c->a, waiting, 1u);
    close_line(w, e->a, 1);

    return;
  }

  sim_event next = *e;
  answer_plan plan = { 0 };
  const behaviour *acts = behaviour_make(g->behaviour);

  if (acts->answer != NULL && lab_random_chance(&w->behaviour_random, g->misbehaves)) {
    acts->answer(w, c->relay, e->block, &plan);
  }

  if (plan.silent || plan.closes) {
    if (plan.closes) {
      close_line(w, e->a, 1);
    }

    return;
  }

  /* A relay cannot forge what is sealed. All it can do to a message is to spoil it. */
  next.flags |= (plan.flags & (FLAG_FORGED | FLAG_MALFORMED | FLAG_EMPTY | FLAG_OTHER | FLAG_SHORT | FLAG_REPLAY)) != 0u ? FLAG_DAMAGED : 0u;

  transit t = send_over(w, c->relay, to, &c->lines[2 + back], w->now + plan.delay, e->bytes, &relay->relay_free, rate, 1);

  if (t.lost) {
    return;
  }

  next.kind = EVENT_MESSAGE;
  next.at = t.arrives;
  next.flags &= (uint16_t)~FLAG_READ;
  next.message = t.broken ? (uint8_t)MESSAGE_CLOSE : next.message;
  next.flags |= t.damaged ? FLAG_DAMAGED : 0u;
  queue_push(&w->queue, next);

  if (t.twice) {
    queue_push(&w->queue, next);
  }
}

static void on_watch(world *w, const sim_event *e) {
  connection *c = &w->connections[e->a];
  uint64_t limit = w->scenario->limits.request_timeout;

  if (c->turn != e->turn || c->state == LINE_FREE) {
    return;
  }

  sim_node *a = &w->nodes[c->a];

  if (c->state != LINE_OPEN) {
    w->counts.timeouts++;
    break_line(w, e->a, c->a, 1, "handshake.timeout");

    return;
  }

  if ((c->in_flight > 0u || !c->mapped) && w->now - c->progress_at >= limit) {
    w->counts.timeouts++;
    break_line(w, e->a, c->a, 1, "transfer.timeout");

    return;
  }

  if (c->in_flight == 0u && c->mapped && a->have_count < w->blocks) {
    /* First what a slow line keeps waiting for, then what the peer got since */
    for (uint32_t i = 0u; i < a->held_count; ++i) {
      const connection *other = &w->connections[a->held[i]];

      if (other->a == c->a && other->in_flight > 0u && w->now - other->progress_at > STALE) {
        ask(w, e->a, 1);
        break;
      }
    }

    if (c->in_flight == 0u && ++c->idle_rounds > 5u && a->known_count > w->scenario->limits.connections) {
      break_line(w, e->a, c->a, 1, "peer.useless");

      return;
    }

    if (c->in_flight == 0u) {
      say(w, e->a, 0, MESSAGE_MAP, 0u, 0u, ASK_BYTES);
    }
  } else if (c->in_flight > 0u) {
    c->idle_rounds = 0u;
  }

  watch(w, e->a, TICK);
}

/* The directory: who has the object, told by those who have it */

/* The line of datagrams between a participant and a directory */
static line_state *mail_between(world *w, uint32_t from, uint32_t to) {
  for (uint32_t i = 0u; i < w->directory_count; ++i) {
    if (w->directories[i] == to) {
      return &w->mail[2u * ((size_t)from * w->directory_count + i)];
    }

    if (w->directories[i] == from) {
      return &w->mail[2u * ((size_t)to * w->directory_count + i) + 1u];
    }
  }

  return w->mail;
}

static void datagram(world *w, uint32_t from, uint32_t to, message_kind message, uint32_t bytes) {
  transit t = send_over(w, from, to, mail_between(w, from, to), w->now, bytes, &w->nodes[from].up_free, group_of(w, from)->upload, 0);

  if (!t.lost && !t.damaged) {
    sim_event e = { .at = t.arrives, .kind = EVENT_MESSAGE, .message = (uint8_t)message, .a = from, .b = to, .bytes = bytes, .turn = w->nodes[to].turn };

    queue_push(&w->queue, e);

    if (t.twice) {
      queue_push(&w->queue, e);
    }
  }
}

static uint32_t host_of(const world *w, uint32_t who) {
  return group_of(w, who)->behaviour == BEHAVIOUR_SYBIL ? w->node_count + w->nodes[who].group : who; /* Many names, one address */
}

static void keep_record(world *w, sim_node *directory, uint32_t who) {
  uint32_t same_host = 0u;

  for (uint32_t i = 0u; i < directory->record_count; ++i) {
    if (directory->records[i].who == who) {
      return;
    }

    same_host += directory->records[i].host == host_of(w, who);
  }

  if (directory->records == NULL) {
    directory->records = (directory_record *)lab_alloc(RECORDS_PER_KEY, sizeof(directory_record));
  }

  if (directory->record_count >= RECORDS_PER_KEY || same_host >= RECORDS_PER_KEY_AND_HOST) {
    w->counts.records_refused++;

    return;
  }

  directory->records[directory->record_count++] = (directory_record){ who, host_of(w, who) };
}

static void hear_datagram(world *w, const sim_event *e) {
  sim_node *to = &w->nodes[e->b];

  if (to->state != NODE_LIVE || to->turn != e->turn || still_reading(w, e->b, e)) {
    return;
  }

  if (e->message == MESSAGE_FIND) {
    datagram(w, e->b, e->a, MESSAGE_REPLY, 700u);
  } else if (e->message == MESSAGE_ANNOUNCE) {
    keep_record(w, to, e->a);
  } else {
    const sim_node *directory = &w->nodes[e->a];
    int lies = behaviour_make(group_of(w, e->a)->behaviour)->hostile;
    uint32_t first = lab_random_below(&w->choice_random, directory->record_count);

    for (uint32_t i = 0u; i < RECORDS_IN_REPLY && i < directory->record_count && !lies; ++i) {
      world_know(w, e->b, directory->records[(first + i) % directory->record_count].who);
    }

    for (uint32_t i = 0u; i < 4u && lies; ++i) {
      world_know(w, e->b, lab_random_below(&w->choice_random, w->node_count));
      w->counts.false_records++;
    }

    if (to->have_count > 0u || behaviour_make(group_of(w, e->b)->behaviour)->claims_all) {
      datagram(w, e->b, e->a, MESSAGE_ANNOUNCE, 88u);
    }

    world_connect(w, e->b);
  }
}

static void look(world *w, uint32_t who) {
  const sim_node *n = &w->nodes[who];

  if (n->state != NODE_LIVE || w->directory_count == 0u || w->nodes[who].draining) {
    return;
  }

  for (uint32_t i = 0u; i < w->directory_count; ++i) {
    if (w->directories[i] != who) {
      w->counts.lookups++;
      datagram(w, who, w->directories[i], MESSAGE_FIND, FIND_BYTES);
    }
  }

  if (!is_finished(w, who) || n->done_at == 0u) {
    world_later(w, n->have_count == 0u ? LOOK_FIRST : LOOK_AGAIN, EVENT_LOOK, who, 0u);
  }
}

uint64_t world_start_time(const world *w, uint32_t who) {
  const lab_group *g = group_of(w, who);

  return g->start + (g->spread > 0u ? g->spread * (who - g->first) / g->count : 0u);
}

void world_start_node(world *w, uint32_t who) {
  sim_node *n = &w->nodes[who];
  const lab_group *g = group_of(w, who);

  if (n->state == NODE_LIVE || n->state == NODE_REMOVED) {
    return;
  }

  w->counts.restarts += n->state == NODE_STOPPED;

  int again = n->state == NODE_STOPPED;

  n->state = NODE_LIVE;
  n->turn++;
  n->started_at = again ? n->started_at : w->now;
  n->retry_at = 0u;
  world_note(w, again ? "participant.restarted" : "participant.started", who, TRACE_NOBODY, n->have_count, 0u);

  if (again && n->wrong_count > 0u) {
    if (has_defect(w, who, DEFECT_TRUST_DISK)) {
      w->counts.wrong_trusted += n->wrong_count;
      world_note(w, "integrity.trusted_disk", who, TRACE_NOBODY, n->wrong_count, 2u);
    } else {
      (void)verify_disk(w, who);
    }
  }

  if (behaviour_make(g->behaviour)->attacks) {
    world_later(w, lab_random_span(&w->behaviour_random, LAB_SECOND), EVENT_ATTACK, who, 0u);
  }

  check_done(w, who);
  world_connect(w, who);
  look(w, who);
}

void world_stop_node(world *w, uint32_t who, int crash, int remove) {
  sim_node *n = &w->nodes[who];

  if (n->state == NODE_REMOVED || (n->state != NODE_LIVE && !remove)) {
    return;
  }

  n->state = NODE_STOPPED;
  n->turn++;
  w->counts.failures++;
  world_note(w, remove ? "participant.removed" : crash ? "participant.crashed" : "participant.stopped", who, TRACE_NOBODY, n->have_count, 1u);

  for (uint32_t i = n->held_count; i-- > 0u;) {
    if (i < n->held_count) {
      uint32_t index = n->held[i];
      connection *c = &w->connections[index];

      if (c->a == who) {
        close_line(w, index, 0);
      } else {
        tell_end(w, index, 1);
      }
    }
  }

  n->sessions = 0u;

  for (uint32_t i = 0u; i < n->held_count; ++i) {
    connection *c = &w->connections[n->held[i]];

    c->admitted = c->relay == who ? 0u : c->admitted;
  }

  n->record_count = 0u;

  for (uint32_t b = 0u; crash && group_of(w, who)->storage.persist_delay > 0u && b < w->blocks; ++b) {
    if (bit_get(n->have, b) && !bit_get(n->safe, b)) {
      w->counts.lost_on_crash++;

      if (lab_random_chance(&w->disk_random, 0.5)) {
        world_drop_block(w, who, b);
      } else if (!bit_get(n->wrong, b)) {
        bit_set(n->wrong, b); /* Half written */
        n->wrong_count++;
      }
    }
  }

  memset(n->asked, 0, w->words * sizeof(uint64_t));

  if (remove) {
    n->state = NODE_REMOVED;
    w->waiting -= n->wants && n->done_at == 0u;
    n->wants = 0u;
  }
}

int world_converged(const world *w) {
  uint64_t all[16] = { 0u };

  if (w->updates_told < w->scenario->updates) {
    return 0;
  }

  for (uint32_t pass = 0u; pass < 2u; ++pass) {
    for (uint32_t i = 0u; i < w->node_count; ++i) {
      const sim_node *n = &w->nodes[i];

      for (uint32_t word = 0u; n->state == NODE_LIVE && n->wants && word < w->update_words; ++word) {
        if (pass == 0u) {
          all[word] |= n->updates[word];
        } else if (n->updates[word] != all[word]) {
          return 0;
        }
      }
    }
  }

  return 1;
}

static void on_update(world *w, uint32_t number) {
  for (uint32_t tries = 0u; tries < 64u; ++tries) {
    uint32_t who = lab_random_below(&w->choice_random, w->node_count);

    if (w->nodes[who].state == NODE_LIVE && w->nodes[who].wants) {
      bit_set(w->nodes[who].updates, number);
      world_note(w, "update.made", who, TRACE_NOBODY, number, 0u);
      spread_update(w, who, number, NOBODY);
      break;
    }
  }

  w->updates_told++;

  if (number + 1u < w->scenario->updates) {
    world_later(w, w->scenario->update_every, EVENT_UPDATE, NOBODY, number + 1u);
  }
}

static void on_rewire(world *w) {
  for (uint32_t i = 0u; i < w->node_count / 4u + 1u; ++i) {
    uint32_t who = lab_random_below(&w->choice_random, w->node_count);

    world_know(w, who, lab_random_below(&w->choice_random, w->node_count));
    world_connect(w, who);
  }

  world_later(w, w->scenario->topology.rewire, EVENT_REWIRE, NOBODY, 0u);
}

static void on_event(world *w, const sim_event *e) {
  int stale = e->a < w->node_count && w->nodes[e->a].turn != e->turn;

  switch ((event_kind)e->kind) {
    case EVENT_MESSAGE:
      if (e->message >= MESSAGE_FIND) {
        hear_datagram(w, e);
      } else {
        hear(w, e);
      }

      return;

    case EVENT_HOP: hop(w, e); return;

    case EVENT_WATCH: on_watch(w, e); return;

    case EVENT_START:
      if (!fault_stops(w, e->a)) {
        world_start_node(w, e->a);
      }

      return;

    case EVENT_CONNECT:
      if (!stale) {
        w->nodes[e->a].retry_at = 0u;
        world_connect(w, e->a);
      }

      return;

    case EVENT_ASK_AGAIN:
      if (!stale) {
        bit_clear(w->nodes[e->a].asked, e->block);
        ask_all(w, e->a);
      }

      return;

    case EVENT_WRITTEN:
      if (!stale) {
        keep_block(w, e->a, e->block, (e->flags & FLAG_FORGED) != 0u);
      }

      return;

    case EVENT_PERSIST:
      if (!stale && e->flags == PERSIST_EXPIRES && bit_get(w->nodes[e->a].have, e->block)) {
        evict(w, e->a, e->block);
      } else if (!stale && bit_get(w->nodes[e->a].have, e->block)) {
        bit_set(w->nodes[e->a].safe, e->block);
      }

      return;

    case EVENT_FAULT: case EVENT_UNDO: {
      const lab_fault *f = &w->scenario->faults[e->block];

      w->last_fault_at = w->now;
      w->faults_left--;

      if (e->kind == EVENT_UNDO) {
        fault_end(w, e->block, e->count);

        return;
      }

      world_note(w, "fault", TRACE_NOBODY, TRACE_NOBODY, e->block, 1u);

      uint32_t number = fault_begin(w, e->block);

      if (f->every > 0u && w->now + f->every <= f->until) {
        w->faults_left++;
        world_later(w, f->every, EVENT_FAULT, NOBODY, e->block);
      }

      if (f->lasts > 0u && fault_lasts(f->action)) {
        sim_event end = { .at = w->now + f->lasts, .kind = EVENT_UNDO, .a = NOBODY, .block = e->block, .count = number };

        w->faults_left++;
        queue_push(&w->queue, end);
      }

      return;
    }

    case EVENT_UPDATE: on_update(w, e->block); return;

    case EVENT_REWIRE: on_rewire(w); return;

    case EVENT_LOOK:
      if (!stale) {
        look(w, e->a);
      }

      return;

    case EVENT_ATTACK:
      if (!stale) {
        behaviour_attack(w, e->a);
      }

      return;

    case EVENT_LIFETIME:
      if (w->connections[e->a].turn == e->turn) {
        close_line(w, e->a, 0);
      }

      return;
  }
}

world *world_new(const lab_scenario *s, lab_trace *trace) {
  world *w = (world *)lab_alloc(1u, sizeof(*w));

  w->scenario = s;
  w->trace = trace;
  w->node_count = s->node_count;
  w->blocks = (uint32_t)((s->object_bytes + s->block_bytes - 1u) / s->block_bytes);
  w->words = (w->blocks + 63u) / 64u;
  w->update_words = (s->updates + 63u) / 64u;
  w->line_random = lab_random_from(s->seed, "lines");
  w->choice_random = lab_random_from(s->seed, "choices");
  w->fault_random = lab_random_from(s->seed, "faults");
  w->disk_random = lab_random_from(s->seed, "storage");
  w->behaviour_random = lab_random_from(s->seed, "behaviour");

  size_t row = 4u * (size_t)w->words + w->update_words;

  w->nodes = (sim_node *)lab_alloc(w->node_count, sizeof(sim_node));
  w->bits = (uint64_t *)lab_alloc(row * w->node_count, sizeof(uint64_t));
  w->relays = (uint32_t *)lab_alloc(w->node_count, sizeof(uint32_t));
  w->directories = (uint32_t *)lab_alloc(w->node_count, sizeof(uint32_t));
  world_set_lines(w);

  /* Faults come before what else is planned for the same moment */
  for (uint32_t i = 0u; i < s->fault_count; ++i) {
    w->faults_left++;
    world_later(w, s->faults[i].at, EVENT_FAULT, NOBODY, i);
  }

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    sim_node *n = &w->nodes[i];

    n->group = scenario_group_of(s, i);

    const lab_group *g = &s->groups[n->group];
    const behaviour *acts = behaviour_make(g->behaviour);
    uint64_t *bits = w->bits + row * i;

    n->have = bits;
    n->asked = bits + w->words;
    n->wrong = bits + 2u * w->words;
    n->safe = bits + 3u * w->words;
    n->updates = bits + 4u * w->words;
    n->region = g->region > 0u ? g->region : i % s->topology.regions;

    for (uint32_t b = 0u; HAS_ROLE(g->roles, ROLE_PRODUCER) && b < w->blocks; ++b) {
      if (g->holds >= 1.0 || (b + i) % 100u < (uint32_t)(g->holds * 100.0)) {
        bit_set(n->have, b);
        bit_set(n->safe, b);
        n->have_count++;
      }
    }

    int small_cache = HAS_ROLE(g->roles, ROLE_CACHE) && ((g->storage.cache_blocks > 0u && g->storage.cache_blocks < w->blocks) || g->storage.cache_life > 0u);

    n->wants = (g->roles & ROLES_FETCHING) != 0u && !acts->hostile && !g->no_link && !small_cache;
    w->waiting += n->wants;

    if (HAS_ROLE(g->roles, ROLE_RELAY)) {
      w->relays[w->relay_count++] = i;
    }

    if (HAS_ROLE(g->roles, ROLE_DIRECTORY)) {
      w->directories[w->directory_count++] = i;
    }

    world_later(w, world_start_time(w, i), EVENT_START, i, 0u);
  }

  w->mail = (line_state *)lab_alloc(2u * (size_t)w->node_count * w->directory_count + 1u, sizeof(line_state));
  topology_make(s->topology.kind)(w);

  if (s->updates > 0u) {
    world_later(w, s->update_every, EVENT_UPDATE, NOBODY, 0u);
  }

  return w;
}

void world_free(world *w) {
  for (uint32_t i = 0u; i < w->node_count; ++i) {
    lab_free(w->nodes[i].known);
    lab_free(w->nodes[i].held);
    lab_free(w->nodes[i].records);
  }

  lab_free(w->nodes);
  lab_free(w->bits);
  strokes_clear(&w->strokes);
  lab_free(w->mail);
  lab_free(w->relays);
  lab_free(w->directories);
  lab_free(w->queue.events);
  lab_free(w->connections);
  lab_free(w->free_connections);
  lab_free(w->connection_bits);
  lab_free(w);
}

int world_run(world *w) {
  sim_event e;

  while (queue_pop(&w->queue, &e)) {
    if (e.at > w->scenario->timeout) {
      w->now = w->scenario->timeout;

      return 1;
    }

    if (++w->counts.processed > w->scenario->limits.events) {
      return 2;
    }

    if (w->queue.count > EVENTS_WAITING) {
      return 4;
    }

    if (w->counts.processed % 4096u == 0u && lab_stopping()) {
      return 3;
    }

    w->now = e.at;
    on_event(w, &e);

    if (w->waiting == 0u && w->faults_left == 0u && (w->scenario->updates == 0u || (w->counts.processed % 64u == 0u && world_converged(w)))) {
      break;
    }
  }

  return 0;
}
