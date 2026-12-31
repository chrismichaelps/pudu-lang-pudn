/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The groups lie one after another in a single list, so a block moves to the
 * next group by changing places with the one at the border.
 */
#include <stdlib.h>
#include "choice.h"

#define ORDER_GROUPS (SDK_CHOICE_HOLDERS + 1u)
#define ASKED_GROUP (SDK_CHOICE_ORDERS * ORDER_GROUPS)
#define NO_GROUP (ASKED_GROUP + 1u)
#define GROUPS (NO_GROUP + 1u)

struct sdk_choice {
  uint32_t blocks;
  uint32_t starts[GROUPS + 1u];     /* Where each group begins, and the end of the last */
  uint32_t *order;                  /* Blocks, group after group */
  uint32_t *places;                 /* Where each block is in the order */
  uint32_t *holders;
  uint8_t *states;                  /* A choice_state each */
  uint8_t *orders;                  /* A choice_order each */
};

sdk_choice *sdk_choice_new(uint32_t blocks) {
  sdk_choice *c = (sdk_choice *)calloc(1u, sizeof(*c));

  if (c == NULL) {
    return NULL;
  }

  size_t room = blocks > 0u ? blocks : 1u;

  c->blocks = blocks;
  c->order = (uint32_t *)malloc(room * sizeof(*c->order));
  c->places = (uint32_t *)malloc(room * sizeof(*c->places));
  c->holders = (uint32_t *)calloc(room, sizeof(*c->holders));
  c->states = (uint8_t *)malloc(room);
  c->orders = (uint8_t *)malloc(room);

  if (c->order == NULL || c->places == NULL || c->holders == NULL || c->states == NULL || c->orders == NULL) {
    sdk_choice_free(c);

    return NULL;
  }

  c->starts[GROUPS] = blocks;

  for (uint32_t i = 0u; i < blocks; ++i) {
    c->order[i] = i;
    c->places[i] = i;
    c->states[i] = CHOICE_NONE;
    c->orders[i] = CHOICE_USUAL;
  }

  return c;
}

void sdk_choice_free(sdk_choice *c) {
  if (c != NULL) {
    free(c->order);
    free(c->places);
    free(c->holders);
    free(c->states);
    free(c->orders);
    free(c);
  }
}

static uint32_t group_of(const sdk_choice *c, uint32_t block) {
  static const uint32_t OTHERS[] = { [CHOICE_ASKED] = ASKED_GROUP, [CHOICE_NONE] = NO_GROUP };
  uint32_t holders = c->holders[block];

  return c->states[block] != CHOICE_FREE ? OTHERS[c->states[block]] : c->orders[block] * ORDER_GROUPS + (holders < SDK_CHOICE_HOLDERS ? holders : SDK_CHOICE_HOLDERS);
}

static void put(sdk_choice *c, uint32_t place, uint32_t block) {
  uint32_t other = c->order[place];
  uint32_t from = c->places[block];

  c->order[from] = other;
  c->places[other] = from;
  c->order[place] = block;
  c->places[block] = place;
}

static void move(sdk_choice *c, uint32_t block, uint32_t from, uint32_t to) {
  for (; from < to; ++from) {
    put(c, --c->starts[from + 1u], block);
  }

  for (; from > to; --from) {
    put(c, c->starts[from]++, block);
  }
}

void sdk_choice_set(sdk_choice *c, uint32_t block, choice_state state) {
  uint32_t from = group_of(c, block);

  c->states[block] = (uint8_t)state;
  move(c, block, from, group_of(c, block));
}

void sdk_choice_prefer(sdk_choice *c, uint32_t block, choice_order order) {
  uint32_t from = group_of(c, block);

  c->orders[block] = (uint8_t)order;
  move(c, block, from, group_of(c, block));
}

void sdk_choice_gain(sdk_choice *c, uint32_t block) {
  uint32_t from = group_of(c, block);

  c->holders[block]++;
  move(c, block, from, group_of(c, block));
}

void sdk_choice_lose(sdk_choice *c, uint32_t block) {
  uint32_t from = group_of(c, block);

  c->holders[block] -= c->holders[block] > 0u;
  move(c, block, from, group_of(c, block));
}

uint32_t sdk_choice_holders(const sdk_choice *c, uint32_t block) { return c->holders[block]; }

int sdk_choice_rarest(const sdk_choice *c, const uint8_t *map, uint32_t random, uint32_t *block) {
  for (uint32_t i = 0u; i < ASKED_GROUP; ++i) {
    uint32_t group = i - i % ORDER_GROUPS + (i + 1u) % ORDER_GROUPS; /* Those without a holder are the last of an order */
    uint32_t first = c->starts[group];
    uint32_t count = c->starts[group + 1u] - first;
    uint32_t at = count > 0u ? random % count : 0u;

    for (uint32_t k = 0u; k < count; ++k) {
      uint32_t b = c->order[first + at];

      if (map[b]) {
        *block = b;

        return 1;
      }

      at = at + 1u < count ? at + 1u : 0u;
    }
  }

  return 0;
}

uint32_t sdk_choice_open(const sdk_choice *c) { return c->starts[NO_GROUP]; }

const uint32_t *sdk_choice_asked(const sdk_choice *c, uint32_t *count) {
  *count = c->starts[ASKED_GROUP + 1u] - c->starts[ASKED_GROUP];

  return c->order + c->starts[ASKED_GROUP];
}
