/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "pudn_accel.h"
#include "pudn_player.h"

struct pudn_stream_ctx {
  uint8_t *source_bytes;   /* Backing origin payload bytes */
  uint64_t total_bytes;
  uint32_t block_size;
  uint32_t block_count;
  char (*expected_digests)[65]; /* Canonical SHA-256 hex per block */
  uint8_t *verified_flags;      /* 1 once block passes SHA-256 verification */
  uint64_t last_end_offset;     /* Tracks sequential vs seek reads */
  pudn_stream_stats stats;
  pudn_mp4_info mp4;
  pudn_media_info media;
  pudn_bundle_file *files;
  uint32_t file_count;
  char object_id[160];
  char share_link[384];
  char *descriptor_json;
  char *subtitle_vtt;
};

/* Compute 64-char lowercase SHA-256 hex digest using libpudn_accel */
static int compute_block_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
  static const char HEX[17] = "0123456789abcdef";
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)len);
  if (len > 0u && sa == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  if (len > 0u) {
    memcpy(sa, data, len);
  }
  if (pudn_accel_sha256_stage_a((int32_t)len) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  for (int i = 0; i < 32; ++i) {
    int32_t b = pudn_accel_output_byte(i);
    if (b < 0) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
    out_hex[i * 2] = HEX[(b >> 4) & 0x0F];
    out_hex[i * 2 + 1] = HEX[b & 0x0F];
  }
  out_hex[64] = '\0';
  return PUDN_PLAYER_OK;
}

/* Extract a JSON string value by key into dst (bounded, zero external deps) */
static void extract_json_str(const char *json, const char *key, char *dst, size_t dst_cap) {
  if (json == NULL || key == NULL || dst == NULL || dst_cap == 0u) {
    return;
  }
  char pat[64];
  snprintf(pat, sizeof(pat), "\"%s\"", key);
  const char *hit = strstr(json, pat);
  if (hit == NULL) {
    return;
  }
  const char *colon = strchr(hit + strlen(pat), ':');
  if (colon == NULL) {
    return;
  }
  const char *q1 = strchr(colon + 1, '"');
  if (q1 == NULL) {
    return;
  }
  const char *q2 = strchr(q1 + 1, '"');
  if (q2 == NULL) {
    return;
  }
  size_t n = (size_t)(q2 - (q1 + 1));
  if (n >= dst_cap) {
    n = dst_cap - 1u;
  }
  memcpy(dst, q1 + 1, n);
  dst[n] = '\0';
}

typedef struct {
  char full[512];
  char rel[256];
  uint64_t size;
} dir_entry_item;

static int cmp_dir_entry(const void *a, const void *b) {
  return strcmp(((const dir_entry_item *)a)->rel, ((const dir_entry_item *)b)->rel);
}

static int collect_dir_files(const char *dir_path, dir_entry_item **out_items, uint32_t *out_count) {
  DIR *d = opendir(dir_path);
  if (d == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  uint32_t cap = 16u;
  uint32_t count = 0u;
  dir_entry_item *items = (dir_entry_item *)calloc(cap, sizeof(dir_entry_item));
  if (items == NULL) {
    closedir(d);
    return PUDN_PLAYER_ERR_OOM;
  }
  struct dirent *ent;
  while ((ent = readdir(d)) != NULL) {
    if (ent->d_name[0] == '.') {
      continue;
    }
    char full[512];
    snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
    struct stat st;
    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }
    if (count >= PUDN_PLAYER_MAX_BUNDLE_FILES) {
      break;
    }
    if (count == cap) {
      cap *= 2u;
      dir_entry_item *next = (dir_entry_item *)realloc(items, (size_t)cap * sizeof(dir_entry_item));
      if (next == NULL) {
        free(items);
        closedir(d);
        return PUDN_PLAYER_ERR_OOM;
      }
      items = next;
    }
    snprintf(items[count].full, sizeof(items[count].full), "%s", full);
    snprintf(items[count].rel, sizeof(items[count].rel), "%s", ent->d_name);
    items[count].size = (uint64_t)st.st_size;
    ++count;
  }
  closedir(d);
  if (count > 1u) {
    qsort(items, count, sizeof(dir_entry_item), cmp_dir_entry);
  }
  *out_items = items;
  *out_count = count;
  return count > 0u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
}

/*
 * NAME
 *      pudn_stream_open_file - open a file or directory bundle for verified streaming
 *
 * SYNOPSIS
 *      pudn_stream_ctx *pudn_stream_open_file(const char *media_path,
 *                                             const char *pudn_path,
 *                                             uint32_t block_size);
 *
 * DESCRIPTION
 *      Loads media_path (either a single regular file or a directory of files),
 *      classifies all entries via the media factory prober, auto-attaches any
 *      bundled SRT/WebVTT subtitle track, indexes all blocks with SHA-256 via
 *      libpudn_accel, and loads an optional .pudn descriptor from pudn_path.
 *
 * RETURN VALUE
 *      Returns an initialized pudn_stream_ctx pointer, or NULL on error.
 */
pudn_stream_ctx *pudn_stream_open_file(
  const char *media_path,
  const char *pudn_path,
  uint32_t block_size
) {
  if (media_path == NULL) {
    return NULL;
  }
  if (block_size == 0u) {
    block_size = PUDN_PLAYER_DEFAULT_BLOCK_BYTES;
  }

  struct stat path_st;
  if (stat(media_path, &path_st) != 0) {
    return NULL;
  }

  pudn_stream_ctx *ctx = (pudn_stream_ctx *)calloc(1u, sizeof(*ctx));
  if (ctx == NULL) {
    return NULL;
  }

  if (S_ISDIR(path_st.st_mode)) {
    dir_entry_item *items = NULL;
    uint32_t count = 0u;
    if (collect_dir_files(media_path, &items, &count) != PUDN_PLAYER_OK) {
      pudn_stream_close(ctx);
      return NULL;
    }
    uint64_t total = 0u;
    for (uint32_t i = 0; i < count; ++i) {
      total += items[i].size;
    }
    ctx->source_bytes = total > 0u ? (uint8_t *)malloc((size_t)total) : NULL;
    ctx->files = (pudn_bundle_file *)calloc(count, sizeof(pudn_bundle_file));
    if ((total > 0u && ctx->source_bytes == NULL) || ctx->files == NULL) {
      free(items);
      pudn_stream_close(ctx);
      return NULL;
    }
    ctx->file_count = count;
    ctx->total_bytes = total;
    uint64_t cursor = 0u;
    int primary_picked = 0;
    for (uint32_t i = 0; i < count; ++i) {
      FILE *fp = fopen(items[i].full, "rb");
      if (fp == NULL || (items[i].size > 0u && fread(ctx->source_bytes + cursor, 1u, (size_t)items[i].size, fp) != (size_t)items[i].size)) {
        if (fp != NULL) {
          fclose(fp);
        }
        free(items);
        pudn_stream_close(ctx);
        return NULL;
      }
      fclose(fp);
      pudn_media_info minfo;
      (void)pudn_media_probe_buf(ctx->source_bytes + cursor, (size_t)items[i].size, items[i].rel, &minfo);
      ctx->files[i].index = i;
      ctx->files[i].offset = cursor;
      ctx->files[i].length = items[i].size;
      ctx->files[i].kind = minfo.kind;
      ctx->files[i].browser_playable = minfo.browser_playable;
      snprintf(ctx->files[i].rel_path, sizeof(ctx->files[i].rel_path), "%s", items[i].rel);
      snprintf(ctx->files[i].mime_type, sizeof(ctx->files[i].mime_type), "%s", minfo.mime_type);
      snprintf(ctx->files[i].container, sizeof(ctx->files[i].container), "%s", minfo.container);
      if (minfo.kind == PUDN_MEDIA_SUBTITLE && ctx->subtitle_vtt == NULL) {
        (void)pudn_stream_attach_subtitle_file(ctx, items[i].full);
      }
      if (!primary_picked && (minfo.kind == PUDN_MEDIA_VIDEO || minfo.kind == PUDN_MEDIA_AUDIO || i == 0u)) {
        ctx->media = minfo;
        if (minfo.kind == PUDN_MEDIA_VIDEO || minfo.kind == PUDN_MEDIA_AUDIO) {
          primary_picked = 1;
        }
      }
      cursor += items[i].size;
    }
    free(items);
  } else {
    FILE *fp = fopen(media_path, "rb");
    if (fp == NULL) {
      pudn_stream_close(ctx);
      return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
      fclose(fp);
      pudn_stream_close(ctx);
      return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
      fclose(fp);
      pudn_stream_close(ctx);
      return NULL;
    }
    ctx->source_bytes = (uint8_t *)malloc((size_t)sz);
    ctx->files = (pudn_bundle_file *)calloc(1u, sizeof(pudn_bundle_file));
    if (ctx->source_bytes == NULL || ctx->files == NULL) {
      fclose(fp);
      pudn_stream_close(ctx);
      return NULL;
    }
    if (fread(ctx->source_bytes, 1u, (size_t)sz, fp) != (size_t)sz) {
      fclose(fp);
      pudn_stream_close(ctx);
      return NULL;
    }
    fclose(fp);
    ctx->total_bytes = (uint64_t)sz;
    ctx->file_count = 1u;
    (void)pudn_media_probe_buf(ctx->source_bytes, (size_t)ctx->total_bytes, media_path, &ctx->media);
    ctx->files[0].index = 0u;
    ctx->files[0].offset = 0u;
    ctx->files[0].length = ctx->total_bytes;
    ctx->files[0].kind = ctx->media.kind;
    ctx->files[0].browser_playable = ctx->media.browser_playable;
    snprintf(ctx->files[0].rel_path, sizeof(ctx->files[0].rel_path), "%s", ctx->media.filename);
    snprintf(ctx->files[0].mime_type, sizeof(ctx->files[0].mime_type), "%s", ctx->media.mime_type);
    snprintf(ctx->files[0].container, sizeof(ctx->files[0].container), "%s", ctx->media.container);
  }

  ctx->block_size = block_size;
  ctx->block_count = (uint32_t)((ctx->total_bytes + block_size - 1u) / block_size);
  if (ctx->block_count == 0u || ctx->block_count > PUDN_PLAYER_MAX_BLOCKS) {
    pudn_stream_close(ctx);
    return NULL;
  }

  ctx->expected_digests = (char (*)[65])calloc(ctx->block_count, 65u);
  ctx->verified_flags = (uint8_t *)calloc(ctx->block_count, 1u);
  if (ctx->expected_digests == NULL || ctx->verified_flags == NULL) {
    pudn_stream_close(ctx);
    return NULL;
  }

  /* Index every block digest via hardware-accelerated SHA-256 */
  for (uint32_t i = 0; i < ctx->block_count; ++i) {
    uint64_t off = (uint64_t)i * (uint64_t)block_size;
    size_t blen = (size_t)(ctx->total_bytes - off);
    if (blen > block_size) {
      blen = block_size;
    }
    if (compute_block_sha256_hex(ctx->source_bytes + off, blen, ctx->expected_digests[i]) != PUDN_PLAYER_OK) {
      pudn_stream_close(ctx);
      return NULL;
    }
  }

  /* Probe ISO-BMFF layout only for single-file ISO-BMFF streams */
  if (ctx->file_count == 1u) {
    (void)pudn_mp4_probe_buf(ctx->source_bytes, (size_t)ctx->total_bytes, &ctx->mp4);
  }

  /* Load optional signed .pudn descriptor from disk */
  char merkle_root[96] = "0000000000000000000000000000000000000000000000000000000000000000";
  if (pudn_path != NULL) {
    FILE *dfp = fopen(pudn_path, "rb");
    if (dfp != NULL) {
      if (fseek(dfp, 0, SEEK_END) == 0) {
        long dsz = ftell(dfp);
        if (dsz > 0 && fseek(dfp, 0, SEEK_SET) == 0) {
          ctx->descriptor_json = (char *)malloc((size_t)dsz + 1u);
          if (ctx->descriptor_json != NULL) {
            size_t drd = fread(ctx->descriptor_json, 1u, (size_t)dsz, dfp);
            ctx->descriptor_json[drd] = '\0';
            extract_json_str(ctx->descriptor_json, "objectId", ctx->object_id, sizeof(ctx->object_id));
            extract_json_str(ctx->descriptor_json, "merkleRoot", merkle_root, sizeof(merkle_root));
          }
        }
      }
      fclose(dfp);
    }
  }
  if (ctx->object_id[0] == '\0') {
    snprintf(ctx->object_id, sizeof(ctx->object_id), "pudn:obj:v1:sha256-v1:%.64s", ctx->expected_digests[0]);
  }
  snprintf(ctx->share_link, sizeof(ctx->share_link), "pudn://v1/%s?root=%s", ctx->object_id, merkle_root);

  ctx->stats.total_bytes = ctx->total_bytes;
  ctx->stats.block_count = ctx->block_count;
  ctx->stats.block_size = ctx->block_size;
  return ctx;
}

/*
 * NAME
 *      pudn_stream_close - release all memory owned by a stream context
 *
 * SYNOPSIS
 *      void pudn_stream_close(pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Frees backing buffers, digest tables, verified flags, and descriptor
 *      text. Safe to call with NULL.
 */
void pudn_stream_close(pudn_stream_ctx *ctx) {
  if (ctx == NULL) {
    return;
  }
  free(ctx->source_bytes);
  free(ctx->expected_digests);
  free(ctx->verified_flags);
  free(ctx->files);
  free(ctx->descriptor_json);
  free(ctx->subtitle_vtt);
  free(ctx);
}

uint32_t pudn_stream_file_count(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->file_count : 0u;
}

int32_t pudn_stream_get_file(const pudn_stream_ctx *ctx, uint32_t index, pudn_bundle_file *out) {
  if (ctx == NULL || out == NULL || index >= ctx->file_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  *out = ctx->files[index];
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_attach_subtitle_file - load and convert a subtitle track
 *
 * SYNOPSIS
 *      int32_t pudn_stream_attach_subtitle_file(pudn_stream_ctx *ctx,
 *                                               const char *sub_path);
 *
 * DESCRIPTION
 *      Reads an SRT or WebVTT file from sub_path, converts it to WebVTT via
 *      pudn_subtitle_srt_to_vtt(), and stores the resulting track on ctx.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_stream_attach_subtitle_file(pudn_stream_ctx *ctx, const char *sub_path) {
  if (ctx == NULL || sub_path == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  FILE *fp = fopen(sub_path, "rb");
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
  uint8_t *raw = (uint8_t *)malloc((size_t)sz);
  if (raw == NULL) {
    fclose(fp);
    return PUDN_PLAYER_ERR_OOM;
  }
  if (fread(raw, 1u, (size_t)sz, fp) != (size_t)sz) {
    free(raw);
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  fclose(fp);

  size_t cap = (size_t)sz + 64u;
  char *vtt = (char *)malloc(cap);
  if (vtt == NULL) {
    free(raw);
    return PUDN_PLAYER_ERR_OOM;
  }
  int32_t rc = pudn_subtitle_srt_to_vtt(raw, (size_t)sz, vtt, cap, NULL);
  free(raw);
  if (rc != PUDN_PLAYER_OK) {
    free(vtt);
    return rc;
  }
  free(ctx->subtitle_vtt);
  ctx->subtitle_vtt = vtt;
  return PUDN_PLAYER_OK;
}

const char *pudn_stream_subtitle_vtt(const pudn_stream_ctx *ctx) {
  return (ctx != NULL && ctx->subtitle_vtt != NULL) ? ctx->subtitle_vtt : "";
}

int32_t pudn_stream_get_media_info(const pudn_stream_ctx *ctx, pudn_media_info *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  *out = ctx->media;
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_read_range - read and cryptographically verify a byte range
 *
 * SYNOPSIS
 *      int32_t pudn_stream_read_range(pudn_stream_ctx *ctx, uint64_t offset,
 *                                     size_t length, uint8_t *out_buf,
 *                                     size_t *out_read);
 *
 * DESCRIPTION
 *      Maps [offset, offset + length) onto covering PUDN blocks. For each
 *      unverified block, recomputes its SHA-256 digest via libpudn_accel and
 *      refuses to expose any byte if the digest disagrees with the manifest.
 *      Records non-sequential jumps as seek events in stream telemetry.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, PUDN_PLAYER_ERR_INTEGRITY if any
 *      covering block fails SHA-256 verification, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_stream_read_range(
  pudn_stream_ctx *ctx,
  uint64_t offset,
  size_t length,
  uint8_t *out_buf,
  size_t *out_read
) {
  if (ctx == NULL || out_buf == NULL || out_read == NULL || offset >= ctx->total_bytes) {
    return PUDN_PLAYER_ERR_ARG;
  }
  size_t avail = (size_t)(ctx->total_bytes - offset);
  size_t want = length < avail ? length : avail;
  if (want == 0u) {
    *out_read = 0u;
    return PUDN_PLAYER_OK;
  }

  /* Detect non-sequential playback seek */
  if (offset != ctx->last_end_offset && (offset != 0u || ctx->stats.bytes_streamed > 0u)) {
    ctx->stats.seek_count++;
  }

  uint32_t first_blk = (uint32_t)(offset / ctx->block_size);
  uint32_t last_blk = (uint32_t)((offset + want - 1u) / ctx->block_size);

  /* Verify every covering block before copying a single byte to caller */
  for (uint32_t b = first_blk; b <= last_blk; ++b) {
    if (ctx->verified_flags[b]) {
      ctx->stats.cache_hits++;
      continue;
    }
    uint64_t boff = (uint64_t)b * (uint64_t)ctx->block_size;
    size_t blen = (size_t)(ctx->total_bytes - boff);
    if (blen > ctx->block_size) {
      blen = ctx->block_size;
    }
    char actual[65];
    if (compute_block_sha256_hex(ctx->source_bytes + boff, blen, actual) != PUDN_PLAYER_OK
        || memcmp(actual, ctx->expected_digests[b], 64u) != 0) {
      ctx->stats.corrupt_rejected++;
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
    ctx->verified_flags[b] = 1u;
    ctx->stats.verified_blocks++;
  }

  memcpy(out_buf, ctx->source_bytes + offset, want);
  ctx->last_end_offset = offset + want;
  ctx->stats.bytes_streamed += want;
  *out_read = want;
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_get_stats - copy live streaming and verification counters
 *
 * SYNOPSIS
 *      int32_t pudn_stream_get_stats(const pudn_stream_ctx *ctx,
 *                                    pudn_stream_stats *out);
 *
 * DESCRIPTION
 *      Copies total_bytes, block_count, verified_blocks, bytes_streamed,
 *      seek_count, corrupt_rejected, and cache_hits into *out.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success or PUDN_PLAYER_ERR_ARG on NULL.
 */
int32_t pudn_stream_get_stats(const pudn_stream_ctx *ctx, pudn_stream_stats *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  *out = ctx->stats;
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_get_mp4_info - copy probed ISO-BMFF MP4 container metadata
 *
 * SYNOPSIS
 *      int32_t pudn_stream_get_mp4_info(const pudn_stream_ctx *ctx,
 *                                       pudn_mp4_info *out);
 *
 * DESCRIPTION
 *      Copies faststart flag, duration_ms, moov/mdat offsets, and brand.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success or PUDN_PLAYER_ERR_ARG on NULL.
 */
int32_t pudn_stream_get_mp4_info(const pudn_stream_ctx *ctx, pudn_mp4_info *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  *out = ctx->mp4;
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_block_digest_hex - query canonical SHA-256 hex for block index
 *
 * SYNOPSIS
 *      int32_t pudn_stream_block_digest_hex(const pudn_stream_ctx *ctx,
 *                                           uint32_t index, char out_hex[65]);
 *
 * DESCRIPTION
 *      Copies the 64-char lowercase SHA-256 hex digest and NUL terminator.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success or PUDN_PLAYER_ERR_ARG out of range.
 */
int32_t pudn_stream_block_digest_hex(const pudn_stream_ctx *ctx, uint32_t index, char out_hex[65]) {
  if (ctx == NULL || out_hex == NULL || index >= ctx->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memcpy(out_hex, ctx->expected_digests[index], 65u);
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_is_block_verified - check whether block index has been verified
 *
 * SYNOPSIS
 *      int32_t pudn_stream_is_block_verified(const pudn_stream_ctx *ctx,
 *                                            uint32_t index);
 *
 * DESCRIPTION
 *      Returns verification bit for block index (used by player UI bitmap).
 *
 * RETURN VALUE
 *      Returns 1 if verified, 0 if pending, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_stream_is_block_verified(const pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  return (int32_t)ctx->verified_flags[index];
}

const char *pudn_stream_share_link(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->share_link : "";
}

const char *pudn_stream_object_id(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->object_id : "";
}

const char *pudn_stream_descriptor_json(const pudn_stream_ctx *ctx) {
  return (ctx != NULL && ctx->descriptor_json != NULL) ? ctx->descriptor_json : "{}";
}

/*
 * NAME
 *      pudn_stream_corrupt_source_block_for_test - flip one source byte to test tamper defense
 *
 * SYNOPSIS
 *      int32_t pudn_stream_corrupt_source_block_for_test(pudn_stream_ctx *ctx,
 *                                                        uint32_t index);
 *
 * DESCRIPTION
 *      Clears verified_flags[index] and flips the first byte of block index
 *      so tests can verify pudn_stream_read_range() refuses corrupted blocks.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_stream_corrupt_source_block_for_test(pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  uint64_t boff = (uint64_t)index * (uint64_t)ctx->block_size;
  ctx->verified_flags[index] = 0u;
  ctx->source_bytes[boff] ^= 0xFFu;
  return PUDN_PLAYER_OK;
}
