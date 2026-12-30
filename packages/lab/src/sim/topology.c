/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Who knows whom at the beginning. A participant connects only to those it
 * knows, so a topology is no more than a first list of acquaintances.
 */
#include "world.h"

static int is_peer(const world *w, uint32_t who) {
  uint32_t roles = group_of(w, who)->roles;

  return (roles & ~(1u << ROLE_RELAY | 1u << ROLE_DIRECTORY)) != 0u;
}

static uint32_t list_peers(const world *w, uint32_t *peers) {
  uint32_t count = 0u;

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    if (is_peer(w, i)) {
      peers[count++] = i;
    }
  }

  return count;
}

static void both(world *w, uint32_t a, uint32_t b) {
  world_know(w, a, b);
  world_know(w, b, a);
}

/* Everybody knows those who had the object at the beginning */
static void to_producers(world *w) {
  for (uint32_t i = 0u; i < w->node_count; ++i) {
    for (uint32_t g = 0u; is_peer(w, i) && g < w->scenario->group_count; ++g) {
      const lab_group *group = &w->scenario->groups[g];
      uint32_t many = group->count < w->scenario->topology.degree ? group->count : w->scenario->topology.degree;

      for (uint32_t k = 0u; HAS_ROLE(group->roles, ROLE_PRODUCER) && k < many; ++k) {
        world_know(w, i, group->first + (i + k) % group->count);
      }
    }
  }
}

static void some_others(world *w, const uint32_t *peers, uint32_t count) {
  for (uint32_t i = 0u; i < count; ++i) {
    for (uint32_t k = 0u; count > 1u && k < w->scenario->topology.degree; ++k) {
      both(w, peers[i], peers[lab_random_below(&w->choice_random, count)]);
    }
  }
}

#define WITH_PEERS(name) \
  static void name##_of(world *w, const uint32_t *peers, uint32_t count); \
  static void name(world *w) { \
    uint32_t *peers = (uint32_t *)lab_alloc(w->node_count, sizeof(uint32_t)); \
    name##_of(w, peers, list_peers(w, peers)); \
    lab_free(peers); \
  } \
  static void name##_of(world *w, const uint32_t *peers, uint32_t count)

WITH_PEERS(star) {
  for (uint32_t i = 1u; i < count; ++i) {
    both(w, peers[0], peers[i]);
  }
}

/* A full mesh of many thousands would be nothing but its list */
#define MESH_MOST 512u
WITH_PEERS(mesh) {
  if (count > MESH_MOST) {
    some_others(w, peers, count);
    to_producers(w);

    return;
  }

  for (uint32_t i = 0u; i < count; ++i) {
    for (uint32_t j = i + 1u; j < count; ++j) {
      both(w, peers[i], peers[j]);
    }
  }
}

WITH_PEERS(partial_mesh) {
  for (uint32_t i = 1u; i < count; ++i) {
    both(w, peers[i], peers[i - 1u]); /* A chain keeps it in one piece */
  }

  some_others(w, peers, count);
}

WITH_PEERS(tree) {
  uint32_t branches = w->scenario->topology.degree > 0u ? w->scenario->topology.degree : 1u;

  for (uint32_t i = 1u; i < count; ++i) {
    both(w, peers[i], peers[(i - 1u) / branches]);
  }
}

/* A tree whose brothers know each other as well */
WITH_PEERS(hierarchy) {
  uint32_t branches = w->scenario->topology.degree > 0u ? w->scenario->topology.degree : 1u;

  for (uint32_t i = 1u; i < count; ++i) {
    both(w, peers[i], peers[(i - 1u) / branches]);

    if (i + 1u < count && (i - 1u) / branches == i / branches) {
      both(w, peers[i], peers[i + 1u]);
    }
  }
}

/* Mostly neighbours of the same region, and a few far away */
WITH_PEERS(regions) {
  uint32_t many = w->scenario->topology.regions;

  for (uint32_t i = 0u; i < count; ++i) {
    if (i >= many) {
      both(w, peers[i], peers[i - many]);
    }

    if (i > 0u && i < many) {
      both(w, peers[i], peers[i - 1u]);
    }
  }

  some_others(w, peers, count);
}

WITH_PEERS(dynamic) {
  for (uint32_t i = 1u; i < count; ++i) {
    both(w, peers[i], peers[i - 1u]);
  }

  some_others(w, peers, count);
  world_later(w, w->scenario->topology.rewire > 0u ? w->scenario->topology.rewire : LAB_SECOND, EVENT_REWIRE, NOBODY, 0u);
}

static void by_directory(world *w) { (void)w; /* They know only the directories, and ask them */ }

static const topology_builder BUILDERS[TOPOLOGY_COUNT] = {
  [TOPOLOGY_DIRECT] = to_producers, [TOPOLOGY_RELAY] = mesh, [TOPOLOGY_MULTI_RELAY] = mesh, [TOPOLOGY_STAR] = star, [TOPOLOGY_MESH] = mesh,
  [TOPOLOGY_PARTIAL_MESH] = partial_mesh, [TOPOLOGY_TREE] = tree, [TOPOLOGY_HIERARCHY] = hierarchy, [TOPOLOGY_REGIONS] = regions,
  [TOPOLOGY_PARTITIONED] = mesh, [TOPOLOGY_DYNAMIC] = dynamic, [TOPOLOGY_DIRECTORY] = by_directory
};

topology_builder topology_make(topology_kind kind) { return BUILDERS[kind]; }
