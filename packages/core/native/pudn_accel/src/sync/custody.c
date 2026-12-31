/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdlib.h>
#include <string.h>
#include "pudn_internal.h"

#define PUDN_CUSTODY_MAX_BLOCKS (1024 * 1024)

static uint64_t *g_custody_words = NULL;
static uint32_t g_custody_blocks = 0;
static uint32_t g_custody_word_count = 0;

/*
 * NAME
 *      pudn_accel_custody_init - allocate and clear a 64-bit custody bitmap
 *
 * SYNOPSIS
 *      int32_t pudn_accel_custody_init(int32_t block_count);
 *
 * DESCRIPTION
 *      Allocates ceil(block_count / 64) 64-bit words (up to 1,048,576 blocks
 *      = 128 KiB) and clears all bits to 0.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG if block_count is
 *      out of range, or PUDN_RC_ALLOC_FAILED on memory exhaustion.
 */
int32_t pudn_accel_custody_init(int32_t block_count) {
  if (block_count <= 0 || block_count > PUDN_CUSTODY_MAX_BLOCKS) {
    return PUDN_RC_INVALID_ARG;
  }

  uint32_t words = ((uint32_t)block_count + 63u) / 64u;
  uint64_t *next = (uint64_t *)realloc(g_custody_words, (size_t)words * sizeof(uint64_t));

  if (next == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  memset(next, 0, (size_t)words * sizeof(uint64_t));
  g_custody_words = next;
  g_custody_blocks = (uint32_t)block_count;
  g_custody_word_count = words;

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_custody_ack_range - mark a contiguous block range acknowledged
 *
 * SYNOPSIS
 *      int32_t pudn_accel_custody_ack_range(int32_t start_idx, int32_t count);
 *
 * DESCRIPTION
 *      Sets bits [start_idx, start_idx + count) in the custody bitmap using
 *      64-bit end-index validation to prevent signed wraparound. Idempotent.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, or PUDN_RC_INVALID_ARG on bad bounds.
 */
int32_t pudn_accel_custody_ack_range(int32_t start_idx, int32_t count) {
  if (g_custody_words == NULL || start_idx < 0 || count < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t end = (uint64_t)start_idx + (uint64_t)count;

  if (end > (uint64_t)g_custody_blocks) {
    return PUDN_RC_INVALID_ARG;
  }

  for (uint32_t i = (uint32_t)start_idx; i < (uint32_t)end; ++i) {
    g_custody_words[i >> 6u] |= (1ULL << (i & 63u));
  }

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_custody_is_acked - query acknowledgment state of one block
 *
 * SYNOPSIS
 *      int32_t pudn_accel_custody_is_acked(int32_t index);
 *
 * DESCRIPTION
 *      Tests bit index in g_custody_words.
 *
 * RETURN VALUE
 *      Returns 1 if acknowledged, 0 if unacknowledged, or PUDN_RC_INVALID_ARG
 *      when uninitialized or index is out of bounds.
 */
int32_t pudn_accel_custody_is_acked(int32_t index) {
  if (g_custody_words == NULL || index < 0 || (uint32_t)index >= g_custody_blocks) {
    return PUDN_RC_INVALID_ARG;
  }

  uint32_t i = (uint32_t)index;

  return (g_custody_words[i >> 6u] & (1ULL << (i & 63u))) != 0ULL ? 1 : 0;
}

/*
 * NAME
 *      pudn_accel_custody_acked_count - count acknowledged blocks via popcount
 *
 * SYNOPSIS
 *      int32_t pudn_accel_custody_acked_count(void);
 *
 * DESCRIPTION
 *      Sums __builtin_popcountll() across all 64-bit words in g_custody_words.
 *
 * RETURN VALUE
 *      Returns total acknowledged blocks, or 0 if uninitialized.
 */
int32_t pudn_accel_custody_acked_count(void) {
  if (g_custody_words == NULL) {
    return 0;
  }

  int32_t total = 0;

  for (uint32_t w = 0; w < g_custody_word_count; ++w) {
    total += __builtin_popcountll(g_custody_words[w]);
  }

  return total;
}
