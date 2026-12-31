/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_choice - the blocks a download may ask for, by how many sources hold them
 *
 * DESCRIPTION
 *      Every block is in one group. A free block, which is wanted and asked of
 *      nobody, is in the group of its order and its number of connected holders. A block that
 *      was asked for is in a group of its own, and one that needs nothing is in
 *      none. Moving a block costs the same whatever the size of the object, and
 *      the rarest free block of the first order is the first one of the lowest
 *      group.
 *
 *      Nothing here is locked. The object that owns it guards it.
 */
#ifndef PUDN_SDK_CHOICE_H
#define PUDN_SDK_CHOICE_H

#include <stdint.h>

#define SDK_CHOICE_HOLDERS 16u      /* Counted up to here, more are as good */

/* What is asked for before the rest, and what after it */
typedef enum { CHOICE_EARLY = 0, CHOICE_USUAL = 1, CHOICE_LATE = 2 } choice_order;
#define SDK_CHOICE_ORDERS 3u

typedef enum { CHOICE_FREE = 0, CHOICE_ASKED = 1, CHOICE_NONE = 2 } choice_state;

typedef struct sdk_choice sdk_choice;

/* Every block begins with nobody holding it, of the usual order and in no group */
sdk_choice *sdk_choice_new(uint32_t blocks);
void sdk_choice_free(sdk_choice *c);

void sdk_choice_set(sdk_choice *c, uint32_t block, choice_state state);
void sdk_choice_prefer(sdk_choice *c, uint32_t block, choice_order order);

/* One source more or fewer holds the block */
void sdk_choice_gain(sdk_choice *c, uint32_t block);
void sdk_choice_lose(sdk_choice *c, uint32_t block);
uint32_t sdk_choice_holders(const sdk_choice *c, uint32_t block);

/*
 * The free block with the fewest holders among those in map, one byte a block,
 * and of the first order that has any.
 * Among equals the search begins at random, so sources asked at the same time
 * lead to different blocks. A block no source is known to hold comes last.
 */
int sdk_choice_rarest(const sdk_choice *c, const uint8_t *map, uint32_t random, uint32_t *block);

/* How many blocks are free or asked for */
uint32_t sdk_choice_open(const sdk_choice *c);

/* The blocks that were asked for, in no order */
const uint32_t *sdk_choice_asked(const sdk_choice *c, uint32_t *count);

#endif
