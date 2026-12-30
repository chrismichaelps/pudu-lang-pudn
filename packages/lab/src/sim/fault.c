/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Faults, each an action with its undoing. They are planned as events, so they
 * fall on the same moment in every repetition.
 */
#include "world.h"

#include <string.h>

void world_set_lines(world *w) {
  for (uint32_t a = 0u; a < w->scenario->group_count; ++a) {
    for (uint32_t b = 0u; b < w->scenario->group_count; ++b) {
      w->lines[a][b] = *scenario_line(w->scenario, a, b);

      for (uint32_t i = 0u; i < w->scenario->fault_count; ++i) {
        const lab_fault *f = &w->scenario->faults[i];
        int forth = scenario_group(w->scenario, f->line.from) == (int)a && scenario_group(w->scenario, f->line.to) == (int)b;
        int back = scenario_group(w->scenario, f->line.from) == (int)b && scenario_group(w->scenario, f->line.to) == (int)a;
        int all = f->line.from[0] == '\0' && f->line.to[0] == '\0';

        if (f->action == FAULT_LINK && (w->active_faults >> i & 1u) != 0u && (all || forth || (back && !f->line.one_way))) {
          w->lines[a][b] = f->line.link;
        }
      }
    }
  }
}

typedef void (*node_action)(world *w, const lab_fault *fault, uint32_t who);

/* Whom a fault meets: a number or a share of its group, drawn without repeating */
static void for_each(world *w, const lab_fault *f, node_action act) {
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
    act(w, f, who);
  }

  lab_free(list);
}

static void stop_one(world *w, const lab_fault *f, uint32_t who) { world_stop_node(w, who, f->action == FAULT_CRASH, f->action == FAULT_REMOVE); }

static void start_one(world *w, const lab_fault *f, uint32_t who) { (void)f; world_start_node(w, who); }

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

static void allow_one(world *w, const lab_fault *f, uint32_t who) {
  sim_node *n = &w->nodes[who];

  (void)f;
  n->disk_full = 0u;
  n->denied = 0u;
  n->certificate_expired = 0u;
  n->draining = 0u;
  world_connect(w, who);
}

#define PER_NODE(name, action) static void name(world *w, const lab_fault *f, uint32_t index) { (void)index; for_each(w, f, action); }
PER_NODE(do_stop, stop_one)
PER_NODE(do_restart, start_one)
PER_NODE(do_damage, damage_one)
PER_NODE(do_truncate, truncate_one)
PER_NODE(do_fill, fill_one)
PER_NODE(do_deny, deny_one)
PER_NODE(do_allow, allow_one)
PER_NODE(do_expire, expire_one)
PER_NODE(do_drain, drain_one)

static void do_partition(world *w, const lab_fault *f, uint32_t index) {
  (void)index;

  for (uint32_t a = 0u; a < w->scenario->group_count; ++a) {
    for (uint32_t b = 0u; b < w->scenario->group_count; ++b) {
      int split = f->side[a] != LAB_NO_GROUP && f->side[b] != LAB_NO_GROUP && f->side[a] != f->side[b];

      w->apart[a][b] |= (uint8_t)(split && (!f->one_way || f->side[a] < f->side[b]));
    }
  }
}

static void do_heal(world *w, const lab_fault *f, uint32_t index) {
  (void)f;
  (void)index;
  memset(w->apart, 0, sizeof(w->apart));

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    world_connect(w, i);
  }
}

static void do_link(world *w, const lab_fault *f, uint32_t index) {
  (void)f;
  w->active_faults |= 1ull << index;
  world_set_lines(w);
}

static void undo_link(world *w, const lab_fault *f, uint32_t index) {
  (void)f;
  w->active_faults &= ~(1ull << index);
  world_set_lines(w);
}

static const struct { fault_action act; fault_action undo; } ACTIONS[FAULT_COUNT] = {
  [FAULT_STOP] = { do_stop, NULL }, [FAULT_CRASH] = { do_stop, NULL }, [FAULT_RESTART] = { do_restart, NULL }, [FAULT_REMOVE] = { do_stop, NULL },
  [FAULT_PARTITION] = { do_partition, do_heal }, [FAULT_HEAL] = { do_heal, NULL }, [FAULT_LINK] = { do_link, undo_link },
  [FAULT_CORRUPT_STORAGE] = { do_damage, NULL }, [FAULT_TRUNCATE_STORAGE] = { do_truncate, NULL }, [FAULT_FILL_STORAGE] = { do_fill, NULL },
  [FAULT_DENY_STORAGE] = { do_deny, NULL }, [FAULT_ALLOW_STORAGE] = { do_allow, NULL }, [FAULT_EXPIRE_CERTIFICATE] = { do_expire, NULL },
  [FAULT_DRAIN] = { do_drain, NULL }
};

fault_action fault_make(fault_kind kind) { return ACTIONS[kind].act; }

void fault_undo(world *w, const lab_fault *f, uint32_t index) {
  if (f->action == FAULT_STOP || f->action == FAULT_CRASH) {
    /* Everybody of the group that is down comes back */
    lab_fault all = *f;

    all.count = 0u;
    all.share = 1.0;
    for_each(w, &all, start_one);
  } else if (f->action == FAULT_FILL_STORAGE || f->action == FAULT_DENY_STORAGE || f->action == FAULT_EXPIRE_CERTIFICATE || f->action == FAULT_DRAIN) {
    lab_fault all = *f;

    all.count = 0u;
    all.share = 1.0;
    for_each(w, &all, allow_one);
  } else if (ACTIONS[f->action].undo != NULL) {
    ACTIONS[f->action].undo(w, f, index);
  }
}
