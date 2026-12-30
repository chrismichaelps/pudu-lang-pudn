/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Faults, each an action with its undoing. They are planned as events, so they
 * fall on the same moment in every repetition.
 */
#include "world.h"

void world_set_lines(world *w) {
  for (uint32_t a = 0u; a < w->scenario->group_count; ++a) {
    for (uint32_t b = 0u; b < w->scenario->group_count; ++b) {
      w->lines[a][b] = strokes_line(&w->strokes, w->scenario, a, b);
    }
  }

  strokes_apart(&w->strokes, w->scenario, w->apart);
}

typedef void (*node_action)(world *w, const lab_fault *fault, uint32_t who);

/* Whom a fault meets: a number or a share of its group, drawn without repeating */
static void for_each(world *w, const lab_fault *f, uint32_t number, node_action act) {
  int only = f->group[0] != '\0' ? scenario_group(w->scenario, f->group) : -1;
  uint32_t first = only >= 0 ? w->scenario->groups[only].first : 0u;
  uint32_t many = only >= 0 ? w->scenario->groups[only].count : w->node_count;
  uint32_t wanted = f->count > 0u ? f->count : (uint32_t)(f->share * many + 0.5);
  uint32_t *list = (uint32_t *)lab_alloc(many, sizeof(uint32_t));

  for (uint32_t i = 0u; i < many; ++i) {
    list[i] = first + i;
  }

  for (uint32_t i = 0u; i < wanted && i < many; ++i) {
    uint32_t j = i + lab_random_below(&w->fault_random, many - i);
    uint32_t who = list[j];

    list[j] = list[i];
    stroke_hit(&w->strokes, number, who);
    act(w, f, who);
  }

  lab_free(list);
}

static void stop_one(world *w, const lab_fault *f, uint32_t who) { world_stop_node(w, who, f->action == FAULT_CRASH, f->action == FAULT_REMOVE); }

/* Lifts stops and crashes from a participant and starts it */
static void start_one(world *w, const lab_fault *f, uint32_t who) {
  (void)f;
  strokes_free_one(&w->strokes, w->scenario, FAULT_STOP, who);
  strokes_free_one(&w->strokes, w->scenario, FAULT_CRASH, who);
  world_start_node(w, who);
}

static void damage_one(world *w, const lab_fault *f, uint32_t who) {
  sim_node *n = &w->nodes[who];

  for (uint32_t b = 0u; b < w->blocks; ++b) {
    if (bit_get(n->have, b) && !bit_get(n->wrong, b) && lab_random_chance(&w->fault_random, f->damage)) {
      bit_set(n->wrong, b);
      n->wrong_count++;
    }
  }

  world_note(w, "storage.damaged", who, TRACE_NOBODY, n->wrong_count, 1u);
}

/* The end of the file is gone, and a participant sees that it is shorter */
static void truncate_one(world *w, const lab_fault *f, uint32_t who) {
  uint32_t from = w->blocks - (uint32_t)(w->blocks * f->damage + 0.5);

  for (uint32_t b = from; b < w->blocks; ++b) {
    world_drop_block(w, who, b);
  }

  world_note(w, "storage.truncated", who, TRACE_NOBODY, w->blocks - from, 1u);
  world_connect(w, who);
}

static void fill_one(world *w, const lab_fault *f, uint32_t who) { (void)f; w->nodes[who].disk_full = 1u; }

static void deny_one(world *w, const lab_fault *f, uint32_t who) { (void)f; w->nodes[who].denied = 1u; }

static void expire_one(world *w, const lab_fault *f, uint32_t who) { (void)f; w->nodes[who].certificate_expired = 1u; }

static void drain_one(world *w, const lab_fault *f, uint32_t who) { (void)f; w->nodes[who].draining = 1u; }

/* Sets the conditions of a participant from the strokes that apply to it */
static void settle(world *w, uint32_t who) {
  const strokes *s = &w->strokes;
  sim_node *n = &w->nodes[who];

  n->disk_full = (uint8_t)strokes_hold(s, w->scenario, FAULT_FILL_STORAGE, who);
  n->denied = (uint8_t)strokes_hold(s, w->scenario, FAULT_DENY_STORAGE, who);
  n->certificate_expired = (uint8_t)strokes_hold(s, w->scenario, FAULT_EXPIRE_CERTIFICATE, who);
  n->draining = (uint8_t)strokes_hold(s, w->scenario, FAULT_DRAIN, who);
  world_connect(w, who);
}

static void allow_one(world *w, const lab_fault *f, uint32_t who) {
  (void)f;
  strokes_free_one(&w->strokes, w->scenario, FAULT_FILL_STORAGE, who);
  strokes_free_one(&w->strokes, w->scenario, FAULT_DENY_STORAGE, who);
  settle(w, who);
}

#define PER_NODE(name, action) static void name(world *w, const lab_fault *f, uint32_t number) { for_each(w, f, number, action); }
PER_NODE(do_stop, stop_one)
PER_NODE(do_restart, start_one)
PER_NODE(do_damage, damage_one)
PER_NODE(do_truncate, truncate_one)
PER_NODE(do_fill, fill_one)
PER_NODE(do_deny, deny_one)
PER_NODE(do_allow, allow_one)
PER_NODE(do_expire, expire_one)
PER_NODE(do_drain, drain_one)

/* Sets the lines from the strokes in effect */
static void do_lines(world *w, const lab_fault *f, uint32_t number) {
  (void)f;
  (void)number;
  world_set_lines(w);
}

static void do_heal(world *w, const lab_fault *f, uint32_t number) {
  (void)f;
  (void)number;
  strokes_end_kind(&w->strokes, w->scenario, FAULT_PARTITION);
  world_set_lines(w);

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    world_connect(w, i);
  }
}

/* Called with the participants of a stroke after it has ended */
typedef void (*fault_release)(world *w, const uint32_t *victims, uint32_t count);

int fault_stops(const world *w, uint32_t who) {
  return strokes_hold(&w->strokes, w->scenario, FAULT_STOP, who) || strokes_hold(&w->strokes, w->scenario, FAULT_CRASH, who);
}

static void release_stopped(world *w, const uint32_t *victims, uint32_t count) {
  for (uint32_t i = 0u; i < count; ++i) {
    if (!fault_stops(w, victims[i]) && w->now >= world_start_time(w, victims[i])) {
      world_start_node(w, victims[i]);
    }
  }
}

static void release_settled(world *w, const uint32_t *victims, uint32_t count) {
  for (uint32_t i = 0u; i < count; ++i) {
    settle(w, victims[i]);
  }
}

static void release_lines(world *w, const uint32_t *victims, uint32_t count) {
  (void)victims;
  (void)count;
  world_set_lines(w);

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    world_connect(w, i);
  }
}

static const struct { fault_action act; fault_release release; } ACTIONS[FAULT_COUNT] = {
  [FAULT_STOP] = { do_stop, release_stopped }, [FAULT_CRASH] = { do_stop, release_stopped }, [FAULT_RESTART] = { do_restart, NULL },
  [FAULT_REMOVE] = { do_stop, NULL }, [FAULT_PARTITION] = { do_lines, release_lines }, [FAULT_HEAL] = { do_heal, NULL }, [FAULT_LINK] = { do_lines, release_lines },
  [FAULT_CORRUPT_STORAGE] = { do_damage, NULL }, [FAULT_TRUNCATE_STORAGE] = { do_truncate, NULL }, [FAULT_FILL_STORAGE] = { do_fill, release_settled },
  [FAULT_DENY_STORAGE] = { do_deny, release_settled }, [FAULT_ALLOW_STORAGE] = { do_allow, NULL }, [FAULT_EXPIRE_CERTIFICATE] = { do_expire, release_settled },
  [FAULT_DRAIN] = { do_drain, release_settled }
};

uint32_t fault_begin(world *w, uint32_t index) {
  const lab_fault *f = &w->scenario->faults[index];
  uint32_t number = stroke_begin(&w->strokes, index);

  ACTIONS[f->action].act(w, f, number);

  /* Kinds without an end */
  if (ACTIONS[f->action].release == NULL) {
    stroke_end(&w->strokes, number);
  }

  return number;
}

int fault_lasts(fault_kind kind) { return ACTIONS[kind].release != NULL; }

void fault_end(world *w, uint32_t index, uint32_t number) {
  fault_release release = ACTIONS[w->scenario->faults[index].action].release;
  stroke ended = w->strokes.all[number];

  w->strokes.all[number] = (stroke){ .lives = 0u };

  if (release != NULL) {
    release(w, ended.victims, ended.count);
  }

  lab_free(ended.victims);
}
