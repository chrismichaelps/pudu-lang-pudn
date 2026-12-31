/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdlib.h>
#include <string.h>
#include "pudn_internal.h"

#define PUDN_BLOOM_MIN_BITS 64
#define PUDN_BLOOM_MAX_BITS (8 * 1024 * 1024)
#define PUDN_BLOOM_HASH_PROBES 4u

static uint8_t *g_bloom_bits = NULL;
static uint32_t g_bloom_bit_count = 0;

/* 64-bit FNV-1a hash for Bloom probe indexing */
static uint64_t fnv1a_64(const uint8_t *data, size_t len, uint64_t seed) {
  uint64_t h = seed;

  for (size_t i = 0; i < len; ++i) {
    h ^= (uint64_t)data[i];
    h *= 1099511628211ULL;
  }

  return h;
}

/*
 * NAME
 *      pudn_accel_bloom_init - allocate and clear a Bloom prefilter bitset
 *
 * SYNOPSIS
 *      int32_t pudn_accel_bloom_init(int32_t bit_count);
 *
 * DESCRIPTION
 *      Allocates and zeroes a bitset of bit_count bits in [64, 8388608]
 *      (up to 1 MiB) for set-reconciliation prefiltering.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG if bit_count is
 *      out of range, or PUDN_RC_ALLOC_FAILED on memory exhaustion.
 */
int32_t pudn_accel_bloom_init(int32_t bit_count) {
  if (bit_count < PUDN_BLOOM_MIN_BITS || bit_count > PUDN_BLOOM_MAX_BITS) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t bytes = ((size_t)bit_count + 7u) / 8u;
  uint8_t *next = (uint8_t *)realloc(g_bloom_bits, bytes);

  if (next == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  memset(next, 0, bytes);
  g_bloom_bits = next;
  g_bloom_bit_count = (uint32_t)bit_count;

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_bloom_insert_stage_a - insert staged key into Bloom filter
 *
 * SYNOPSIS
 *      int32_t pudn_accel_bloom_insert_stage_a(int32_t byte_len);
 *
 * DESCRIPTION
 *      Sets four Kirsch-Mitzenmacher double-hashed bit positions for
 *      g_pudn_stage_a[0..byte_len) in the active Bloom bitset.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success or PUDN_RC_INVALID_ARG on error.
 */
int32_t pudn_accel_bloom_insert_stage_a(int32_t byte_len) {
  if (g_bloom_bits == NULL || g_bloom_bit_count == 0 || byte_len <= 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || n > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t h1 = fnv1a_64(g_pudn_stage_a, n, 14695981039346656037ULL);
  uint64_t h2 = fnv1a_64(g_pudn_stage_a, n, 0x9E3779B97F4A7C15ULL) | 1ULL;

  for (uint32_t k = 0; k < PUDN_BLOOM_HASH_PROBES; ++k) {
    uint32_t bit = (uint32_t)((h1 + (uint64_t)k * h2) % (uint64_t)g_bloom_bit_count);

    g_bloom_bits[bit >> 3u] = (uint8_t)(g_bloom_bits[bit >> 3u] | (uint8_t)(1u << (bit & 7u)));
  }

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_bloom_contains_stage_a - test probable membership of staged key
 *
 * SYNOPSIS
 *      int32_t pudn_accel_bloom_contains_stage_a(int32_t byte_len);
 *
 * DESCRIPTION
 *      Probes the four double-hashed bit positions for g_pudn_stage_a[0..byte_len).
 *
 * RETURN VALUE
 *      Returns 0 if definitely absent, 1 if probably present, or
 *      PUDN_RC_INVALID_ARG if uninitialized or out of bounds.
 */
int32_t pudn_accel_bloom_contains_stage_a(int32_t byte_len) {
  if (g_bloom_bits == NULL || g_bloom_bit_count == 0 || byte_len <= 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || n > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t h1 = fnv1a_64(g_pudn_stage_a, n, 14695981039346656037ULL);
  uint64_t h2 = fnv1a_64(g_pudn_stage_a, n, 0x9E3779B97F4A7C15ULL) | 1ULL;

  for (uint32_t k = 0; k < PUDN_BLOOM_HASH_PROBES; ++k) {
    uint32_t bit = (uint32_t)((h1 + (uint64_t)k * h2) % (uint64_t)g_bloom_bit_count);

    if ((g_bloom_bits[bit >> 3u] & (uint8_t)(1u << (bit & 7u))) == 0u) {
      return 0;
    }
  }

  return 1;
}
