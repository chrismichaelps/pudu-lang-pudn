/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200112L
#include <stdlib.h>
#include <string.h>
#include "pudn_internal.h"

uint8_t *g_pudn_stage_a = NULL; /* Primary input arena */
size_t g_pudn_stage_a_cap = 0;

uint8_t *g_pudn_stage_b = NULL; /* Secondary input arena */
size_t g_pudn_stage_b_cap = 0;

uint8_t *g_pudn_output = NULL;  /* Result arena */
size_t g_pudn_output_cap = 0;
size_t g_pudn_output_len = 0;   /* Valid byte span in g_pudn_output */

/*
 * NAME
 *      pudn_ensure_buffer - grow a cache-line-aligned staging arena
 *
 * SYNOPSIS
 *      uint8_t *pudn_ensure_buffer(uint8_t **buf, size_t *cap, size_t needed);
 *
 * DESCRIPTION
 *      Ensures *buf points to at least needed bytes aligned to 64 bytes
 *      via posix_memalign(), bounded by PUDN_ACCEL_MAX_STAGE_BYTES (16 MiB).
 *      Prior contents are preserved when reallocating; on failure, *buf and
 *      *cap remain unchanged.
 *
 * RETURN VALUE
 *      Returns the aligned buffer pointer on success, or NULL if needed is
 *      0, exceeds PUDN_ACCEL_MAX_STAGE_BYTES, or allocation fails.
 */
uint8_t *pudn_ensure_buffer(uint8_t **buf, size_t *cap, size_t needed) {
  if (needed == 0 || needed > PUDN_ACCEL_MAX_STAGE_BYTES) {
    return NULL;
  }

  if (*cap >= needed && *buf != NULL) {
    return *buf;
  }

  /* Round up to 64-byte cache line for SIMD loads/stores */
  size_t aligned = (needed + (PUDN_ACCEL_CACHE_LINE_BYTES - 1u))
                 & ~(size_t)(PUDN_ACCEL_CACHE_LINE_BYTES - 1u);

  if (aligned > PUDN_ACCEL_MAX_STAGE_BYTES) {
    aligned = PUDN_ACCEL_MAX_STAGE_BYTES;
  }

  void *next = NULL;

  if (posix_memalign(&next, PUDN_ACCEL_CACHE_LINE_BYTES, aligned) != 0 || next == NULL) {
    return NULL;
  }

  if (*buf != NULL) {
    if (*cap > 0) {
      size_t copy_len = *cap < aligned ? *cap : aligned;

      memcpy(next, *buf, copy_len); /* Preserve prior contents */
    }

    free(*buf);
  }

  *buf = (uint8_t *)next;
  *cap = aligned;

  return *buf;
}

/*
 * NAME
 *      pudn_accel_abi_version - return the compiled C11 ABI version
 *
 * SYNOPSIS
 *      int32_t pudn_accel_abi_version(void);
 *
 * DESCRIPTION
 *      Reports PUDN_ACCEL_ABI_VERSION so foreign callers can verify binary
 *      compatibility before invoking any native kernel.
 *
 * RETURN VALUE
 *      Returns PUDN_ACCEL_ABI_VERSION.
 */
int32_t pudn_accel_abi_version(void) {
  return PUDN_ACCEL_ABI_VERSION;
}

/*
 * NAME
 *      pudn_accel_stage_a - obtain primary input staging buffer address
 *
 * SYNOPSIS
 *      uint64_t pudn_accel_stage_a(int32_t byte_len);
 *
 * DESCRIPTION
 *      Ensures g_pudn_stage_a holds at least byte_len aligned bytes and
 *      returns its address for foreign-runtime bulk copy.
 *
 * RETURN VALUE
 *      Returns the non-zero buffer address on success, or 0 on invalid
 *      length or allocation failure.
 */
uint64_t pudn_accel_stage_a(int32_t byte_len) {
  if (byte_len <= 0) {
    return 0;
  }

  uint8_t *ptr = pudn_ensure_buffer(&g_pudn_stage_a, &g_pudn_stage_a_cap, (size_t)byte_len);

  return (uint64_t)(uintptr_t)ptr;
}

/*
 * NAME
 *      pudn_accel_stage_b - obtain secondary input staging buffer address
 *
 * SYNOPSIS
 *      uint64_t pudn_accel_stage_b(int32_t byte_len);
 *
 * DESCRIPTION
 *      Ensures g_pudn_stage_b holds at least byte_len aligned bytes for
 *      two-input kernels (XOR, GF(2^8), HMAC, AEAD, Reed-Solomon indices).
 *
 * RETURN VALUE
 *      Returns the non-zero buffer address on success, or 0 on invalid
 *      length or allocation failure.
 */
uint64_t pudn_accel_stage_b(int32_t byte_len) {
  if (byte_len <= 0) {
    return 0;
  }

  uint8_t *ptr = pudn_ensure_buffer(&g_pudn_stage_b, &g_pudn_stage_b_cap, (size_t)byte_len);

  return (uint64_t)(uintptr_t)ptr;
}

/*
 * NAME
 *      pudn_accel_output_len - query valid byte count in output arena
 *
 * SYNOPSIS
 *      int32_t pudn_accel_output_len(void);
 *
 * DESCRIPTION
 *      Returns the number of valid bytes produced by the most recent kernel.
 *      Failed authentication or malformed decompression resets this to 0.
 *
 * RETURN VALUE
 *      Returns g_pudn_output_len as a non-negative int32_t.
 */
int32_t pudn_accel_output_len(void) {
  return (int32_t)g_pudn_output_len;
}

/*
 * NAME
 *      pudn_accel_output_byte - read one bounds-checked byte from output arena
 *
 * SYNOPSIS
 *      int32_t pudn_accel_output_byte(int32_t index);
 *
 * DESCRIPTION
 *      Reads g_pudn_output[index] after validating 0 <= index < g_pudn_output_len.
 *
 * RETURN VALUE
 *      Returns an unsigned byte in [0, 255], or PUDN_RC_INVALID_ARG if
 *      uninitialized or out of range.
 */
int32_t pudn_accel_output_byte(int32_t index) {
  if (g_pudn_output == NULL || index < 0 || (size_t)index >= g_pudn_output_len) {
    return PUDN_RC_INVALID_ARG;
  }

  return (int32_t)g_pudn_output[index];
}

/*
 * NAME
 *      pudn_accel_output_copy - copy the leading output bytes to caller memory
 *
 * SYNOPSIS
 *      int32_t pudn_accel_output_copy(uint8_t *dst, size_t len);
 *
 * DESCRIPTION
 *      Bulk counterpart of pudn_accel_output_byte() for native callers.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK, or PUDN_RC_INVALID_ARG when fewer than len bytes
 *      are valid.
 */
int32_t pudn_accel_output_copy(uint8_t *dst, size_t len) {
  if (dst == NULL || len > g_pudn_output_len) {
    return PUDN_RC_INVALID_ARG;
  }

  if (len > 0u) {
    memcpy(dst, g_pudn_output, len);
  }

  return PUDN_RC_OK;
}
