/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <string.h>
#include "pudn_internal.h"

#define RS_MAX_DATA_SHARDS 64
#define RS_MAX_PARITY_SHARDS 32
#define RS_MAX_TOTAL_SHARDS (RS_MAX_DATA_SHARDS + RS_MAX_PARITY_SHARDS)

/* Cauchy matrix element inv((data_shards + parity_row) ^ col) */
static uint8_t cauchy_entry(int32_t data_shards, int32_t parity_row, int32_t col) {
  uint8_t x = (uint8_t)(data_shards + parity_row);
  uint8_t y = (uint8_t)col;

  return pudn_gf256_inv_byte((uint8_t)(x ^ y));
}

/*
 * NAME
 *      pudn_accel_rs_encode - encode Cauchy Reed-Solomon parity shards
 *
 * SYNOPSIS
 *      int32_t pudn_accel_rs_encode(int32_t data_shards,
 *                                   int32_t parity_shards,
 *                                   int32_t shard_len);
 *
 * DESCRIPTION
 *      Reads data_shards equal-length blocks from g_pudn_stage_a and writes
 *      parity_shards parity blocks into g_pudn_output using Cauchy coefficients
 *      C[r][c] = inv((data_shards + r) ^ c) over GF(2^8).
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on invalid counts,
 *      PUDN_RC_OVERFLOW if stripe exceeds 16 MiB, or PUDN_RC_ALLOC_FAILED.
 */
int32_t pudn_accel_rs_encode(int32_t data_shards, int32_t parity_shards, int32_t shard_len) {
  pudn_gf256_init();

  if (data_shards < 1 || data_shards > RS_MAX_DATA_SHARDS
      || parity_shards < 1 || parity_shards > RS_MAX_PARITY_SHARDS
      || shard_len <= 0) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t in_check = (uint64_t)data_shards * (uint64_t)shard_len;
  uint64_t out_check = (uint64_t)parity_shards * (uint64_t)shard_len;

  if (in_check > (uint64_t)PUDN_ACCEL_MAX_STAGE_BYTES
      || out_check > (uint64_t)PUDN_ACCEL_MAX_STAGE_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t k = (size_t)data_shards;
  size_t m = (size_t)parity_shards;
  size_t slen = (size_t)shard_len;
  size_t in_bytes = (size_t)in_check;
  size_t out_bytes = (size_t)out_check;

  if (g_pudn_stage_a == NULL || in_bytes > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, out_bytes);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  memset(out, 0, out_bytes);

  for (size_t r = 0; r < m; ++r) {
    uint8_t *parity_dst = out + r * slen;

    for (size_t c = 0; c < k; ++c) {
      uint8_t coeff = cauchy_entry(data_shards, (int32_t)r, (int32_t)c);

      pudn_gf256_mul_add_buf(parity_dst, g_pudn_stage_a + c * slen, slen, coeff);
    }
  }

  g_pudn_output_len = out_bytes;

  return PUDN_RC_OK;
}

/* Gauss-Jordan matrix inversion over GF(2^8) */
static int invert_gf256_matrix(
  uint8_t mat[RS_MAX_DATA_SHARDS][RS_MAX_DATA_SHARDS],
  uint8_t inv[RS_MAX_DATA_SHARDS][RS_MAX_DATA_SHARDS],
  size_t n
) {
  for (size_t r = 0; r < n; ++r) {
    for (size_t c = 0; c < n; ++c) {
      inv[r][c] = (r == c) ? 1u : 0u;
    }
  }

  for (size_t col = 0; col < n; ++col) {
    /* Locate non-zero pivot row */
    size_t pivot = col;

    while (pivot < n && mat[pivot][col] == 0u) {
      pivot++;
    }

    if (pivot == n) {
      return PUDN_RC_INVALID_ARG;
    }

    if (pivot != col) {
      /* Swap pivot row into diagonal position */
      for (size_t j = 0; j < n; ++j) {
        uint8_t tmp = mat[col][j];

        mat[col][j] = mat[pivot][j];
        mat[pivot][j] = tmp;

        tmp = inv[col][j];
        inv[col][j] = inv[pivot][j];
        inv[pivot][j] = tmp;
      }
    }

    /* Normalize pivot row to unit diagonal */
    uint8_t diag_inv = pudn_gf256_inv_byte(mat[col][col]);

    for (size_t j = 0; j < n; ++j) {
      mat[col][j] = pudn_gf256_mul_byte(mat[col][j], diag_inv);
      inv[col][j] = pudn_gf256_mul_byte(inv[col][j], diag_inv);
    }

    /* Eliminate column entries in all other rows */
    for (size_t r = 0; r < n; ++r) {
      if (r == col || mat[r][col] == 0u) {
        continue;
      }

      uint8_t factor = mat[r][col];

      for (size_t j = 0; j < n; ++j) {
        mat[r][j] = (uint8_t)(mat[r][j] ^ pudn_gf256_mul_byte(factor, mat[col][j]));
        inv[r][j] = (uint8_t)(inv[r][j] ^ pudn_gf256_mul_byte(factor, inv[col][j]));
      }
    }
  }

  return PUDN_RC_OK;
}

/*
 * NAME
 *      pudn_accel_rs_reconstruct - recover all data shards from any k survivors
 *
 * SYNOPSIS
 *      int32_t pudn_accel_rs_reconstruct(int32_t data_shards,
 *                                        int32_t parity_shards,
 *                                        int32_t shard_len);
 *
 * DESCRIPTION
 *      Reads data_shards surviving shards from g_pudn_stage_a and their 1-byte
 *      indices (0..data_shards+parity_shards-1) from g_pudn_stage_b, inverts
 *      the selected submatrix via Gauss-Jordan elimination over GF(2^8), and
 *      writes all data_shards reconstructed original blocks into g_pudn_output.
 *
 * RETURN VALUE
 *      Returns PUDN_RC_OK on success, PUDN_RC_INVALID_ARG on duplicate or
 *      out-of-range indices, PUDN_RC_OVERFLOW, or PUDN_RC_ALLOC_FAILED.
 */
int32_t pudn_accel_rs_reconstruct(int32_t data_shards, int32_t parity_shards, int32_t shard_len) {
  pudn_gf256_init();

  if (data_shards < 1 || data_shards > RS_MAX_DATA_SHARDS
      || parity_shards < 1 || parity_shards > RS_MAX_PARITY_SHARDS
      || shard_len <= 0) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t buf_check = (uint64_t)data_shards * (uint64_t)shard_len;

  if (buf_check > (uint64_t)PUDN_ACCEL_MAX_STAGE_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t k = (size_t)data_shards;
  size_t total_shards = (size_t)(data_shards + parity_shards);
  size_t slen = (size_t)shard_len;
  size_t buf_bytes = (size_t)buf_check;

  if (g_pudn_stage_a == NULL || buf_bytes > g_pudn_stage_a_cap
      || g_pudn_stage_b == NULL || k > g_pudn_stage_b_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t seen[RS_MAX_TOTAL_SHARDS];

  memset(seen, 0, sizeof(seen));

  uint8_t submat[RS_MAX_DATA_SHARDS][RS_MAX_DATA_SHARDS];
  uint8_t invmat[RS_MAX_DATA_SHARDS][RS_MAX_DATA_SHARDS];

  for (size_t r = 0; r < k; ++r) {
    uint8_t idx = g_pudn_stage_b[r];

    if ((size_t)idx >= total_shards || seen[idx]) {
      return PUDN_RC_INVALID_ARG;
    }

    seen[idx] = 1u;

    if ((size_t)idx < k) {
      for (size_t c = 0; c < k; ++c) {
        submat[r][c] = (c == (size_t)idx) ? 1u : 0u;
      }
    } else {
      int32_t parity_row = (int32_t)idx - data_shards;

      for (size_t c = 0; c < k; ++c) {
        submat[r][c] = cauchy_entry(data_shards, parity_row, (int32_t)c);
      }
    }
  }

  if (invert_gf256_matrix(submat, invmat, k) != PUDN_RC_OK) {
    return PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, buf_bytes);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  memset(out, 0, buf_bytes);

  for (size_t r = 0; r < k; ++r) {
    uint8_t *dst = out + r * slen;

    for (size_t c = 0; c < k; ++c) {
      uint8_t coeff = invmat[r][c];

      if (coeff != 0u) {
        pudn_gf256_mul_add_buf(dst, g_pudn_stage_a + c * slen, slen, coeff);
      }
    }
  }

  g_pudn_output_len = buf_bytes;

  return PUDN_RC_OK;
}
