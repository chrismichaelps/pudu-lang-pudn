/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <math.h>
#include <string.h>
#include "pudn_internal.h"

#define LZ_HASH_BITS 14u
#define LZ_HASH_SIZE (1u << LZ_HASH_BITS)
#define LZ_MAX_DIST 65535u
#define LZ_MIN_MATCH 4u
#define LZ_MAX_MATCH 130u
#define LZ_MAX_LITERAL_RUN 128u
#define LZ_HEADER_BYTES 4u

static int32_t g_lz_hash_table[LZ_HASH_SIZE];

/* Knuth multiplicative 4-byte hash into g_lz_hash_table */
static uint32_t lz_hash4(const uint8_t *p) {
  uint32_t v = ((uint32_t)p[0])
             | ((uint32_t)p[1] << 8u)
             | ((uint32_t)p[2] << 16u)
             | ((uint32_t)p[3] << 24u);

  return (v * 2654435761u) >> (32u - LZ_HASH_BITS);
}

static void write_le32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8u) & 0xFFu);
  p[2] = (uint8_t)((v >> 16u) & 0xFFu);
  p[3] = (uint8_t)((v >> 24u) & 0xFFu);
}

static uint32_t read_le32(const uint8_t *p) {
  return ((uint32_t)p[0])
       | ((uint32_t)p[1] << 8u)
       | ((uint32_t)p[2] << 16u)
       | ((uint32_t)p[3] << 24u);
}

/*
 * NAME
 *      pudn_accel_compressibility_score - estimate Shannon entropy in permille
 *
 * SYNOPSIS
 *      int32_t pudn_accel_compressibility_score(int32_t byte_len);
 *
 * DESCRIPTION
 *      Histograms byte frequencies across g_pudn_stage_a[0..byte_len) and
 *      scales Shannon entropy H / 8.0 into [0, 1000] (0 = constant bytes,
 *      1000 = uniform 8 bits/byte).
 *
 * RETURN VALUE
 *      Returns an entropy score in [0, 1000], or PUDN_RC_INVALID_ARG on error.
 */
int32_t pudn_accel_compressibility_score(int32_t byte_len) {
  if (byte_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  if (byte_len == 0) {
    return 0;
  }

  size_t n = (size_t)byte_len;

  if (g_pudn_stage_a == NULL || n > g_pudn_stage_a_cap) {
    return PUDN_RC_INVALID_ARG;
  }

  uint32_t hist[256];

  memset(hist, 0, sizeof(hist));

  for (size_t i = 0; i < n; ++i) {
    hist[g_pudn_stage_a[i]]++;
  }

  double inv_n = 1.0 / (double)n;
  double entropy = 0.0;

  for (int b = 0; b < 256; ++b) {
    if (hist[b] > 0u) {
      double p = (double)hist[b] * inv_n;

      entropy -= p * log2(p);
    }
  }

  int32_t permille = (int32_t)((entropy / 8.0) * 1000.0 + 0.5);

  if (permille < 0) {
    permille = 0;
  }

  if (permille > 1000) {
    permille = 1000;
  }

  return permille;
}

/*
 * NAME
 *      pudn_accel_lz_compress - compress staged bytes with bounded LZ77
 *
 * SYNOPSIS
 *      int32_t pudn_accel_lz_compress(int32_t byte_len);
 *
 * DESCRIPTION
 *      Encodes g_pudn_stage_a[0..byte_len) into g_pudn_output with a 4-byte
 *      little-endian uncompressed length header followed by literal-run
 *      (bit 7 = 0) and back-reference match (bit 7 = 1, 16-bit distance)
 *      tokens using static g_lz_hash_table.
 *
 * RETURN VALUE
 *      Returns compressed byte length on success, or PUDN_RC_INVALID_ARG /
 *      PUDN_RC_OVERFLOW / PUDN_RC_ALLOC_FAILED on error.
 */
int32_t pudn_accel_lz_compress(int32_t byte_len) {
  if (byte_len < 0) {
    return PUDN_RC_INVALID_ARG;
  }

  size_t n = (size_t)byte_len;

  if (n > 0u && (g_pudn_stage_a == NULL || n > g_pudn_stage_a_cap)) {
    return PUDN_RC_INVALID_ARG;
  }

  uint64_t worst_check = (uint64_t)LZ_HEADER_BYTES + (uint64_t)n
                       + ((uint64_t)n / (uint64_t)LZ_MAX_LITERAL_RUN) + 4ULL;

  if (worst_check > (uint64_t)PUDN_ACCEL_MAX_STAGE_BYTES) {
    return PUDN_RC_OVERFLOW;
  }

  size_t worst_out = (size_t)worst_check;
  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, worst_out);

  if (out == NULL) {
    return PUDN_RC_ALLOC_FAILED;
  }

  write_le32(out, (uint32_t)n);

  size_t out_pos = LZ_HEADER_BYTES;

  if (n == 0u) {
    g_pudn_output_len = out_pos;

    return (int32_t)out_pos;
  }

  for (size_t i = 0; i < LZ_HASH_SIZE; ++i) {
    g_lz_hash_table[i] = -1;
  }

  const uint8_t *in = g_pudn_stage_a;
  size_t pos = 0u;
  size_t lit_start = 0u;

  while (pos < n) {
    size_t best_len = 0u;
    size_t best_dist = 0u;

    if (pos + LZ_MIN_MATCH <= n) {
      uint32_t h = lz_hash4(in + pos);
      int32_t prev = g_lz_hash_table[h];

      g_lz_hash_table[h] = (int32_t)pos;

      if (prev >= 0 && pos > (size_t)prev) {
        size_t dist = pos - (size_t)prev;

        if (dist <= LZ_MAX_DIST && memcmp(in + prev, in + pos, LZ_MIN_MATCH) == 0) {
          size_t max_len = n - pos;

          if (max_len > LZ_MAX_MATCH) {
            max_len = LZ_MAX_MATCH;
          }

          size_t mlen = LZ_MIN_MATCH;

          while (mlen < max_len && in[(size_t)prev + mlen] == in[pos + mlen]) {
            mlen++;
          }

          best_len = mlen;
          best_dist = dist;
        }
      }
    }

    if (best_len >= LZ_MIN_MATCH) {
      while (lit_start < pos) {
        size_t run = pos - lit_start;

        if (run > LZ_MAX_LITERAL_RUN) {
          run = LZ_MAX_LITERAL_RUN;
        }

        out[out_pos++] = (uint8_t)(run - 1u);
        memcpy(out + out_pos, in + lit_start, run);
        out_pos += run;
        lit_start += run;
      }

      out[out_pos++] = (uint8_t)(0x80u | (best_len - 3u));
      out[out_pos++] = (uint8_t)(best_dist & 0xFFu);
      out[out_pos++] = (uint8_t)((best_dist >> 8u) & 0xFFu);
      pos += best_len;
      lit_start = pos;
    } else {
      pos++;
    }
  }

  while (lit_start < n) {
    size_t run = n - lit_start;

    if (run > LZ_MAX_LITERAL_RUN) {
      run = LZ_MAX_LITERAL_RUN;
    }

    out[out_pos++] = (uint8_t)(run - 1u);
    memcpy(out + out_pos, in + lit_start, run);
    out_pos += run;
    lit_start += run;
  }

  g_pudn_output_len = out_pos;

  return (int32_t)out_pos;
}

/*
 * NAME
 *      pudn_accel_lz_decompress - bomb-safe bounded LZ77 block decoder
 *
 * SYNOPSIS
 *      int32_t pudn_accel_lz_decompress(int32_t comp_len,
 *                                       int32_t max_output_bytes);
 *
 * DESCRIPTION
 *      Validates the 4-byte uncompressed length header against
 *      max_output_bytes before allocating output memory, then decodes literal
 *      and back-reference tokens with strict bounds and dist checks. Resets
 *      g_pudn_output_len to 0 on any malformed stream.
 *
 * RETURN VALUE
 *      Returns decompressed byte length on success, PUDN_RC_OVERFLOW on bomb
 *      limit violation, or PUDN_RC_INVALID_ARG / PUDN_RC_ALLOC_FAILED.
 */
int32_t pudn_accel_lz_decompress(int32_t comp_len, int32_t max_output_bytes) {
  if (comp_len < (int32_t)LZ_HEADER_BYTES || max_output_bytes < 0) {
    g_pudn_output_len = 0u;

    return PUDN_RC_INVALID_ARG;
  }

  size_t clen = (size_t)comp_len;
  size_t max_out = (size_t)max_output_bytes;

  if (max_out > PUDN_ACCEL_MAX_STAGE_BYTES) {
    max_out = PUDN_ACCEL_MAX_STAGE_BYTES;
  }

  if (g_pudn_stage_a == NULL || clen > g_pudn_stage_a_cap) {
    g_pudn_output_len = 0u;

    return PUDN_RC_INVALID_ARG;
  }

  const uint8_t *in = g_pudn_stage_a;
  uint32_t expected_len = read_le32(in); /* Uncompressed byte count header */

  if ((size_t)expected_len > max_out) {
    /* Reject decompression bomb before allocating output */
    g_pudn_output_len = 0u;

    return PUDN_RC_OVERFLOW;
  }

  if (expected_len == 0u) {
    g_pudn_output_len = 0u;

    return clen == LZ_HEADER_BYTES ? 0 : PUDN_RC_INVALID_ARG;
  }

  uint8_t *out = pudn_ensure_buffer(&g_pudn_output, &g_pudn_output_cap, (size_t)expected_len);

  if (out == NULL) {
    g_pudn_output_len = 0u;

    return PUDN_RC_ALLOC_FAILED;
  }

  size_t ip = LZ_HEADER_BYTES;
  size_t op = 0u;

  while (ip < clen) {
    uint8_t tag = in[ip++];

    if ((tag & 0x80u) == 0u) {
      /* Literal run token */
      size_t run = (size_t)tag + 1u;

      if (ip + run > clen || op + run > (size_t)expected_len) {
        g_pudn_output_len = 0u;

        return PUDN_RC_INVALID_ARG;
      }

      memcpy(out + op, in + ip, run);
      ip += run;
      op += run;
    } else {
      /* Back-reference match token */
      size_t mlen = (size_t)(tag & 0x7Fu) + 3u;

      if (ip + 2u > clen) {
        g_pudn_output_len = 0u;

        return PUDN_RC_INVALID_ARG;
      }

      size_t dist = (size_t)in[ip] | ((size_t)in[ip + 1u] << 8u);

      ip += 2u;

      if (dist == 0u || dist > op || op + mlen > (size_t)expected_len) {
        g_pudn_output_len = 0u;

        return PUDN_RC_INVALID_ARG;
      }

      /* Byte-wise copy handles overlapping run-length matches safely */
      for (size_t k = 0; k < mlen; ++k) {
        out[op + k] = out[op - dist + k];
      }

      op += mlen;
    }
  }

  if (op != (size_t)expected_len) {
    g_pudn_output_len = 0u;

    return PUDN_RC_INVALID_ARG;
  }

  g_pudn_output_len = op;

  return (int32_t)op;
}
