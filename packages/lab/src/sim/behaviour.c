/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * How participants behave. Each kind is one entry of a table, chosen once by
 * its kind; the simulation asks the entry and knows no kind itself.
 */
#include "world.h"

#define FLOOD_LINES 32u
#define ATTACK_EVERY (500u * LAB_MS)

static void slow(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)who;
  (void)block;
  plan->delay += LAB_SECOND / 2u + lab_random_span(&w->behaviour_random, LAB_SECOND);
}

static void unreliable(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)who;
  (void)block;

  uint32_t draw = lab_random_below(&w->behaviour_random, 4u);

  plan->silent = draw == 0u;
  plan->closes = draw == 1u;
}

static void forge(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_FORGED;
}

static void swap(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_OTHER;
}

static void cut(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_SHORT;
}

static void malform(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_MALFORMED;
}

static void again(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_REPLAY;
}

static void keep_silent(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->silent = 1u;
}

static void choose(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;

  if ((block + who) % 2u == 0u) {
    plan->flags = FLAG_EMPTY;
  }
}

static void deny(world *w, uint32_t who, uint32_t block, answer_plan *plan) {
  (void)w;
  (void)who;
  (void)block;
  plan->flags = FLAG_EMPTY;
}

static const behaviour BEHAVIOURS[BEHAVIOUR_COUNT] = {
  [BEHAVIOUR_HONEST] = { "follows the protocol", 0u, 0u, 0u, 0u, NULL },
  [BEHAVIOUR_SLOW] = { "answers late", 0u, 0u, 0u, 0u, slow },
  [BEHAVIOUR_UNRELIABLE] = { "is silent or hangs up now and then", 0u, 0u, 0u, 0u, unreliable },
  [BEHAVIOUR_CORRUPT] = { "sends damaged blocks", 1u, 1u, 0u, 0u, forge },
  [BEHAVIOUR_SUBSTITUTE] = { "sends another block than the one asked", 1u, 1u, 0u, 0u, swap },
  [BEHAVIOUR_TRUNCATE] = { "sends blocks cut short", 1u, 1u, 0u, 0u, cut },
  [BEHAVIOUR_MALFORMED] = { "sends frames that break the rules", 1u, 1u, 0u, 0u, malform },
  [BEHAVIOUR_REPLAY] = { "sends sealed frames a second time", 1u, 1u, 0u, 0u, again },
  [BEHAVIOUR_SILENT] = { "takes requests and never answers", 1u, 1u, 0u, 0u, keep_silent },
  [BEHAVIOUR_SELECTIVE] = { "denies half of what it offered", 0u, 0u, 0u, 0u, choose },
  [BEHAVIOUR_FALSE_OFFER] = { "offers blocks it does not have", 1u, 1u, 0u, 0u, deny },
  [BEHAVIOUR_SYBIL] = { "is one of many names of one attacker", 1u, 0u, 0u, 0u, NULL },
  [BEHAVIOUR_COMPROMISED] = { "holds the link and asks for other objects", 1u, 0u, 0u, 0u, NULL },
  [BEHAVIOUR_INTRUDER] = { "calls without proof of the link", 1u, 0u, 0u, 1u, NULL },
  [BEHAVIOUR_FLOOD] = { "opens connections and says nothing", 1u, 0u, 0u, 1u, NULL }
};

const behaviour *behaviour_make(behaviour_kind kind) { return &BEHAVIOURS[kind]; }

void behaviour_attack(world *w, uint32_t who) {
  uint32_t lines = group_of(w, who)->behaviour == BEHAVIOUR_FLOOD ? FLOOD_LINES : 1u;

  for (uint32_t i = 0u; i < lines; ++i) {
    world_know(w, who, lab_random_below(&w->behaviour_random, w->node_count));
  }

  world_connect(w, who);
  world_later(w, ATTACK_EVERY, EVENT_ATTACK, who, 0u);
}
