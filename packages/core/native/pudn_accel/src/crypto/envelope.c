/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include "pudn_internal.h"

/*
 * NAME
 *      pudn_accel_ct_equal - constant-time byte buffer equality comparison
 *
 * SYNOPSIS
 *      int32_t pudn_accel_ct_equal(int32_t byte_len);
 *
 * DESCRIPTION
 *      Compares byte_len bytes in g_pudn_stage_a and g_pudn_stage_b using a
 *      volatile XOR accumulator without short-circuiting, preventing timing
 *      side-channels when verifying MAC tags or cryptographic digests.
 *
 * RETURN VALUE
 *      Returns 1 if all bytes match (including byte_len == 0), 0 if any
 *      byte differs, or PUDN_RC_INVALID_ARG on invalid bounds.
 */
int32_t pudn_accel_ct_equal(int32_t byte_len) {
  if (byte_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  if (byte_len == 0) {
    return 1;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || g_pudn_stage_b == NULL
      || n > g_pudn_stage_a_cap || n > g_pudn_stage_b_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  volatile uint8_t diff = 0; /* Accumulate XOR differences without branching */

  for (size_t i = 0; i < n; ++i) {
    diff = (uint8_t)(diff | (uint8_t)(g_pudn_stage_a[i] ^ g_pudn_stage_b[i]));
  }

  return diff == 0u ? 1 : 0;
}
