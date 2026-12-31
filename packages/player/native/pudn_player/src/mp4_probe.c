/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_player.h"

static uint32_t read_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24u)
       | ((uint32_t)p[1] << 16u)
       | ((uint32_t)p[2] << 8u)
       | ((uint32_t)p[3]);
}

static uint64_t read_be64(const uint8_t *p) {
  return ((uint64_t)read_be32(p) << 32u) | (uint64_t)read_be32(p + 4u);
}

/* Extract movie duration in milliseconds from an mvhd box inside moov */
static uint64_t parse_moov_duration_ms(const uint8_t *moov, size_t moov_len) {
  size_t pos = 8u; /* Skip moov box header */

  while (pos + 8u <= moov_len) {
    uint32_t sz = read_be32(moov + pos);

    if (sz < 8u || pos + sz > moov_len) {
      break;
    }

    if (memcmp(moov + pos + 4u, "mvhd", 4u) == 0 && sz >= 32u) {
      uint8_t version = moov[pos + 8u];

      if (version == 0u) {
        uint32_t timescale = read_be32(moov + pos + 20u);
        uint32_t duration = read_be32(moov + pos + 24u);

        if (timescale > 0u) {
          return ((uint64_t)duration * 1000ULL) / (uint64_t)timescale;
        }
      } else if (version == 1u && sz >= 40u) {
        uint32_t timescale = read_be32(moov + pos + 28u);
        uint64_t duration = read_be64(moov + pos + 32u);

        if (timescale > 0u) {
          /* Overflow-safe 64-bit millisecond conversion */
          uint64_t whole = duration / (uint64_t)timescale;
          uint64_t rem = duration % (uint64_t)timescale;

          return whole * 1000ULL + (rem * 1000ULL) / (uint64_t)timescale;
        }
      }

      break;
    }

    pos += sz;
  }

  return 0ULL;
}

/*
 * NAME
 *      pudn_player_abi_version - return compiled pudn_player C11 ABI version
 *
 * SYNOPSIS
 *      int32_t pudn_player_abi_version(void);
 *
 * DESCRIPTION
 *      Reports PUDN_PLAYER_ABI_VERSION so foreign bindings can verify ABI
 *      compatibility before invoking player or network routines.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_ABI_VERSION (1).
 */
int32_t pudn_player_abi_version(void) {
  return PUDN_PLAYER_ABI_VERSION;
}

/*
 * NAME
 *      pudn_mp4_probe_buf - inspect ISO-BMFF MP4 boxes for streaming metadata
 *
 * SYNOPSIS
 *      int32_t pudn_mp4_probe_buf(const uint8_t *data, size_t len,
 *                                 pudn_mp4_info *out);
 *
 * DESCRIPTION
 *      Walks top-level ISO-BMFF boxes (ftyp, moov, mdat) in data[0..len)
 *      without external libraries, recording major brand, moov/mdat offsets,
 *      faststart readiness (moov before mdat), and mvhd duration in ms.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on valid MP4 container, or PUDN_PLAYER_ERR_ARG
 *      on NULL pointers or missing ftyp box.
 */
int32_t pudn_mp4_probe_buf(const uint8_t *data, size_t len, pudn_mp4_info *out) {
  if (data == NULL || out == NULL || len < 16u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(out, 0, sizeof(*out));
  out->file_size = (uint64_t)len;

  int saw_ftyp = 0;
  int saw_moov = 0;
  int saw_mdat = 0;
  size_t pos = 0u;

  while (pos + 8u <= len) {
    uint64_t box_size = (uint64_t)read_be32(data + pos);
    const uint8_t *type = data + pos + 4u;
    size_t hdr_len = 8u;

    if (box_size == 1u) {
      /* 64-bit extended box size */
      if (pos + 16u > len) {
        break;
      }

      box_size = read_be64(data + pos + 8u);
      hdr_len = 16u;
    } else if (box_size == 0u) {
      /* Box extends to EOF */
      box_size = (uint64_t)(len - pos);
    }

    if (box_size < hdr_len || box_size > (uint64_t)(len - pos)) {
      break;
    }

    if (memcmp(type, "ftyp", 4u) == 0 && box_size >= 12u) {
      saw_ftyp = 1;
      memcpy(out->brand, data + pos + hdr_len, 4u);
      out->brand[4] = '\0';
    } else if (memcmp(type, "moov", 4u) == 0) {
      saw_moov = 1;
      out->moov_offset = (uint64_t)pos;
      out->moov_size = box_size;
      out->duration_ms = parse_moov_duration_ms(data + pos, (size_t)box_size);
    } else if (memcmp(type, "mdat", 4u) == 0 && !saw_mdat) {
      saw_mdat = 1;
      out->mdat_offset = (uint64_t)pos;
    }

    pos += (size_t)box_size;
  }

  if (!saw_ftyp) {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (saw_moov && saw_mdat && out->moov_offset < out->mdat_offset) {
    out->is_faststart = 1; /* Ready for immediate progressive playback */
  }

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_mp4_probe_file - read and inspect an MP4 media file from disk
 *
 * SYNOPSIS
 *      int32_t pudn_mp4_probe_file(const char *path, pudn_mp4_info *out);
 *
 * DESCRIPTION
 *      Loads the file at path into a bounded buffer and delegates to
 *      pudn_mp4_probe_buf() to extract faststart and duration metadata.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, PUDN_PLAYER_ERR_IO on read error,
 *      or PUDN_PLAYER_ERR_ARG if not a valid MP4 container.
 */
int32_t pudn_mp4_probe_file(const char *path, pudn_mp4_info *out) {
  if (path == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  FILE *fp = fopen(path, "rb");

  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  if (fseek(fp, 0, SEEK_END) != 0) {
    fclose(fp);

    return PUDN_PLAYER_ERR_IO;
  }

  long sz = ftell(fp);

  if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
    fclose(fp);

    return PUDN_PLAYER_ERR_IO;
  }

  uint8_t *buf = (uint8_t *)malloc((size_t)sz);

  if (buf == NULL) {
    fclose(fp);

    return PUDN_PLAYER_ERR_OOM;
  }

  size_t rd = fread(buf, 1u, (size_t)sz, fp);

  fclose(fp);

  if (rd != (size_t)sz) {
    free(buf);

    return PUDN_PLAYER_ERR_IO;
  }

  int32_t rc = pudn_mp4_probe_buf(buf, (size_t)sz, out);

  free(buf);

  return rc;
}
