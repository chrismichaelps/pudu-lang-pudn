/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include "pudn_internal.h"

static uint64_t g_gear_table[256]; /* Deterministic SplitMix64 Gear table */
static int g_gear_ready = 0;

static void init_gear_table(void) {
  if (g_gear_ready) {
    return;
  }

  uint64_t state = 0x5055444E5F434443ULL; /* ASCII "PUDN_CDC" seed */

  for (uint32_t i = 0; i < 256u; ++i) {
    state += 0x9E3779B97F4A7C15ULL;

    uint64_t z = state;

    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    g_gear_table[i] = z ^ (z >> 31);
  }

  g_gear_ready = 1;
}

static uint64_t fastcdc_mask(uint32_t avg_size, int shift_delta) {
  uint32_t bits = 0;
  uint32_t v = avg_size;

  while (v > 1u) {
    v >>= 1u;
    bits++;
  }

  int target = (int)bits + shift_delta;

  if (target < 4) {
    target = 4;
  }

  if (target > 24) {
    target = 24;
  }

  return (1ULL << (uint32_t)target) - 1ULL;
}

#define FASTCDC_STEP(FP, DATA, IDX, MASK)               \
  do {                                                  \
    (FP) = ((FP) << 1) + g_gear_table[(DATA)[IDX]];     \
    if (__builtin_expect(((FP) & (MASK)) == 0ULL, 0)) { \
      return (IDX);                                     \
    }                                                   \
  } while (0)

/*
 * NAME
 *      pudn_accel_fastcdc_cut - normalized dual-mask Gear FastCDC scanner
 *
 * SYNOPSIS
 *      int32_t pudn_accel_fastcdc_cut(int32_t total_len,
 *                                     int32_t start_offset,
 *                                     int32_t min_size,
 *                                     int32_t avg_size,
 *                                     int32_t max_size);
 *
 * DESCRIPTION
 *      Scans g_pudn_stage_a starting at start_offset to find a deterministic
 *      content-defined chunk boundary. Bytes below min_size are skipped
 *      without hashing. A stricter Gear mask is applied across
 *      [min_size, avg_size) and a looser mask across [avg_size, max_size)
 *      to concentrate chunk lengths around avg_size.
 *
 * RETURN VALUE
 *      Returns the chosen chunk length in bytes in [min_size, max_size]
 *      (or remaining bytes at EOF), or PUDN_RC_INVALID_ARG on invalid bounds.
 */
int32_t pudn_accel_fastcdc_cut(
  int32_t total_len,
  int32_t start_offset,
  int32_t min_size,
  int32_t avg_size,
  int32_t max_size
) {
  init_gear_table();

  if (g_pudn_stage_a == NULL || total_len <= 0 || start_offset < 0 || start_offset >= total_len) {
    return PUDN_RC_INVALID_ARG;
  }

  if ((size_t)total_len > g_pudn_stage_a_cap || min_size <= 0 || avg_size < min_size || max_size < avg_size) {
    return PUDN_RC_INVALID_ARG;
  }

  int32_t remaining = total_len - start_offset;

  if (remaining <= min_size) {
    return remaining; /* Final tail chunk */
  }

  int32_t limit = remaining < max_size ? remaining : max_size;
  int32_t normal_point = avg_size < limit ? avg_size : limit;

  const uint8_t *data = g_pudn_stage_a + start_offset;
  uint64_t mask_s = fastcdc_mask((uint32_t)avg_size, 1);  /* Strict mask */
  uint64_t mask_l = fastcdc_mask((uint32_t)avg_size, -1); /* Loose mask */

  uint64_t fp = 0;      /* Rolling Gear fingerprint */
  int32_t i = min_size; /* Skip sub-minimum prefix */

  /* Normalized region 1: strict mask before avg_size */
  while (i + 4 <= normal_point) {
    __builtin_prefetch(data + i + 256, 0, 1);
    FASTCDC_STEP(fp, data, i, mask_s);
    FASTCDC_STEP(fp, data, i + 1, mask_s);
    FASTCDC_STEP(fp, data, i + 2, mask_s);
    FASTCDC_STEP(fp, data, i + 3, mask_s);
    i += 4;
  }

  for (; i < normal_point; ++i) {
    FASTCDC_STEP(fp, data, i, mask_s);
  }

  /* Normalized region 2: loose mask from avg_size to limit */
  while (i + 4 <= limit) {
    __builtin_prefetch(data + i + 256, 0, 1);
    FASTCDC_STEP(fp, data, i, mask_l);
    FASTCDC_STEP(fp, data, i + 1, mask_l);
    FASTCDC_STEP(fp, data, i + 2, mask_l);
    FASTCDC_STEP(fp, data, i + 3, mask_l);
    i += 4;
  }

  for (; i < limit; ++i) {
    FASTCDC_STEP(fp, data, i, mask_l);
  }

  return limit;
}
