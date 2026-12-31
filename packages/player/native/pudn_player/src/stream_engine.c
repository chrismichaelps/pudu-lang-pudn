/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_format.h"

#define PUDN_LRU_CACHE_SLOTS 256u
#define PUDN_LRU_MIN_SLOTS 4u
#define PUDN_LRU_CACHE_BYTES (64u * 1024u * 1024u) /* Cache ceiling whatever the block size */
#define PUDN_PROBE_PREFIX_BYTES 65536u

typedef struct {
  int valid;
  uint32_t block_index;
  size_t length;
  uint64_t last_used_tick;
  uint8_t *data;
} lru_block_slot;

struct pudn_stream_ctx {
  pthread_mutex_t lock;          /* Serializes concurrent HTTP/peer readers */
  pudn_descriptor *desc;         /* Verified layout, file table, and digests */
  int *file_fds;                 /* Local files in descriptor order, NULL when remote */
  uint8_t *verified_flags;       /* 1 once block passes SHA-256 verification */
  uint8_t *fault_inject_flags;   /* Adversarial test hook: flips byte 0 on read */
  lru_block_slot *lru_slots;     /* Fixed-capacity bounded LRU block cache */
  uint32_t lru_capacity;
  uint64_t lru_clock;
  uint64_t last_end_offset;      /* Tracks sequential vs seek reads */
  pudn_stream_stats stats;
  pudn_mp4_info mp4;
  pudn_media_info media;
  pudn_block_provider_fn provider;
  void *provider_ctx;
  char *share_link;
  char *descriptor_json;
  char *subtitle_vtt;
};

static int compute_block_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
  return pudn_secure_sha256_hex(data, len, out_hex);
}

static size_t expected_block_length(const pudn_stream_ctx *ctx, uint32_t bidx) {
  return (size_t)(ctx->desc->offsets[bidx + 1u] - ctx->desc->offsets[bidx]);
}

static int lru_find_valid_slot(pudn_stream_ctx *ctx, uint32_t bidx) {
  for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
    if (ctx->lru_slots[i].valid && ctx->lru_slots[i].block_index == bidx) {
      ctx->lru_slots[i].last_used_tick = ++ctx->lru_clock;
      ctx->stats.cache_hits++;

      return (int)i;
    }
  }

  return -1;
}

static lru_block_slot *lru_pick_victim(pudn_stream_ctx *ctx) {
  uint32_t victim = 0u;
  uint64_t oldest_tick = UINT64_MAX;

  for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
    if (!ctx->lru_slots[i].valid) {
      victim = i;
      break;
    }

    if (ctx->lru_slots[i].last_used_tick < oldest_tick) {
      oldest_tick = ctx->lru_slots[i].last_used_tick;
      victim = i;
    }
  }

  return &ctx->lru_slots[victim];
}

static lru_block_slot *lru_insert_verified(
  pudn_stream_ctx *ctx,
  uint32_t bidx,
  const uint8_t *data,
  size_t blen
) {
  int hit = lru_find_valid_slot(ctx, bidx);

  if (hit >= 0) {
    return &ctx->lru_slots[hit];
  }

  lru_block_slot *slot = lru_pick_victim(ctx);

  if (slot->data == NULL) {
    slot->data = (uint8_t *)malloc(ctx->desc->max_block_bytes > 0u ? ctx->desc->max_block_bytes : 1u);

    if (slot->data == NULL) {
      return NULL;
    }
  }

  memcpy(slot->data, data, blen);
  slot->valid = 1;
  slot->block_index = bidx;
  slot->length = blen;
  slot->last_used_tick = ++ctx->lru_clock;

  if (ctx->verified_flags[bidx] == 0u) {
    ctx->verified_flags[bidx] = 1u;
    ctx->stats.verified_blocks++;
  }

  return slot;
}

/* Read [offset, offset + len) directly from backing file descriptors via pread() */
static int pread_logical_range(const pudn_stream_ctx *ctx, uint64_t offset, size_t len, uint8_t *dst) {
  size_t copied = 0u;
  uint64_t cur = offset;

  for (uint32_t i = 0; i < ctx->desc->file_count && copied < len; ++i) {
    uint64_t fstart = ctx->desc->files[i].offset;
    uint64_t fend = fstart + ctx->desc->files[i].length;

    if (cur >= fend || cur < fstart) {
      continue;
    }

    uint64_t rel_off = cur - fstart;
    size_t avail = (size_t)(fend - cur);
    size_t want = len - copied;

    if (want > avail) {
      want = avail;
    }

    size_t got = 0u;

    while (got < want) {
      ssize_t n = pread(ctx->file_fds[i], dst + copied + got, want - got, (off_t)(rel_off + got));

      if (n <= 0) {
        return PUDN_PLAYER_ERR_IO;
      }

      got += (size_t)n;
    }

    copied += want;
    cur += want;
  }

  return copied == len ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
}

static lru_block_slot *lru_lookup_or_load(pudn_stream_ctx *ctx, uint32_t bidx) {
  uint64_t boff = ctx->desc->offsets[bidx];
  size_t blen = expected_block_length(ctx, bidx);
  lru_block_slot *slot = lru_pick_victim(ctx);

  if (slot->data == NULL) {
    slot->data = (uint8_t *)malloc(ctx->desc->max_block_bytes > 0u ? ctx->desc->max_block_bytes : 1u);

    if (slot->data == NULL) {
      return NULL;
    }
  }

  slot->valid = 0; /* The victim's old bytes are gone from here on */

  if (pread_logical_range(ctx, boff, blen, slot->data) != PUDN_PLAYER_OK) {
    return NULL;
  }

  if (ctx->fault_inject_flags[bidx] != 0u && blen > 0u) {
    slot->data[0] ^= 0xFFu;
  }

  char actual[65];

  if (compute_block_sha256_hex(slot->data, blen, actual) != PUDN_PLAYER_OK ||
      memcmp(actual, ctx->desc->digests[bidx], 64u) != 0) {
    ctx->stats.corrupt_rejected++;
    slot->valid = 0;

    return NULL;
  }

  slot->valid = 1;
  slot->block_index = bidx;
  slot->length = blen;
  slot->last_used_tick = ++ctx->lru_clock;

  if (ctx->verified_flags[bidx] == 0u) {
    ctx->verified_flags[bidx] = 1u;
    ctx->stats.verified_blocks++;
  }

  return slot;
}

/* First playable file wins, else the first file */
static uint32_t primary_file(const pudn_descriptor *desc) {
  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    if (desc->files[i].kind == PUDN_MEDIA_VIDEO || desc->files[i].kind == PUDN_MEDIA_AUDIO) {
      return i;
    }
  }

  return 0u;
}

static void fill_media_info(pudn_stream_ctx *ctx, const pudn_bundle_file *f) {
  const char *slash = strrchr(f->rel_path, '/');

  ctx->media.kind = f->kind;
  ctx->media.browser_playable = f->browser_playable;
  ctx->media.file_size = f->length;
  ctx->media.is_faststart = 1;
  snprintf(ctx->media.filename, sizeof(ctx->media.filename), "%s", slash != NULL ? slash + 1 : f->rel_path);
  snprintf(ctx->media.mime_type, sizeof(ctx->media.mime_type), "%s", f->mime_type);
  snprintf(ctx->media.container, sizeof(ctx->media.container), "%s", f->container);
}

/* Takes ownership of desc and json, also on failure */
static pudn_stream_ctx *stream_new(pudn_descriptor *desc, char *json, size_t json_len) {
  pudn_stream_ctx *ctx = (pudn_stream_ctx *)calloc(1u, sizeof(*ctx));

  if (ctx == NULL) {
    pudn_descriptor_free(desc);
    free(json);

    return NULL;
  }

  pthread_mutex_init(&ctx->lock, NULL);
  ctx->desc = desc;
  ctx->descriptor_json = json;

  uint32_t slots = desc->max_block_bytes > 0u ? PUDN_LRU_CACHE_BYTES / desc->max_block_bytes : PUDN_LRU_CACHE_SLOTS;

  ctx->lru_capacity = slots > PUDN_LRU_CACHE_SLOTS ? PUDN_LRU_CACHE_SLOTS : slots < PUDN_LRU_MIN_SLOTS ? PUDN_LRU_MIN_SLOTS : slots;
  ctx->lru_slots = (lru_block_slot *)calloc(ctx->lru_capacity, sizeof(lru_block_slot));
  ctx->verified_flags = (uint8_t *)calloc(desc->block_count, 1u);
  ctx->fault_inject_flags = (uint8_t *)calloc(desc->block_count, 1u);

  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_parsed_uri uri;

  if (ctx->lru_slots == NULL || ctx->verified_flags == NULL || ctx->fault_inject_flags == NULL ||
      pudn_publish_link(desc, json, json_len, &uri) != PUDN_PLAYER_OK ||
      pudn_link_format(&uri, &link) != PUDN_PLAYER_OK) {
    pudn_buf_free(&link);
    pudn_stream_close(ctx);

    return NULL;
  }

  ctx->share_link = link.data;
  ctx->stats.total_bytes = desc->total_bytes;
  ctx->stats.block_count = desc->block_count;
  ctx->stats.block_size = desc->block_size > 0u ? desc->block_size : desc->max_block_bytes;
  fill_media_info(ctx, &desc->files[primary_file(desc)]);

  return ctx;
}

static char *local_path(const char *root, int is_folder, const char *rel) {
  size_t cap = strlen(root) + strlen(rel) + 2u;
  char *path = (char *)malloc(cap);

  if (path != NULL) {
    snprintf(path, cap, is_folder ? "%s/%s" : "%s", root, rel);
  }

  return path;
}

static int32_t attach_local_files(pudn_stream_ctx *ctx, const char *root, int is_folder) {
  pudn_descriptor *desc = ctx->desc;

  if (!is_folder && desc->file_count != 1u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  ctx->file_fds = (int *)malloc((size_t)desc->file_count * sizeof(int));

  if (ctx->file_fds == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    ctx->file_fds[i] = -1;
  }

  uint32_t primary = primary_file(desc);

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    const pudn_bundle_file *f = &desc->files[i];
    struct stat st;
    char *path = local_path(root, is_folder, f->rel_path);
    int fd = path != NULL ? open(path, O_RDONLY | (is_folder ? O_NOFOLLOW : 0)) : -1;

    ctx->file_fds[i] = fd;

    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size != f->length) {
      free(path);

      return PUDN_PLAYER_ERR_IO;
    }

    if (f->kind == PUDN_MEDIA_SUBTITLE && ctx->subtitle_vtt == NULL) {
      (void)pudn_stream_attach_subtitle_file(ctx, path);
    }

    if (i == primary) {
      uint8_t *prefix = (uint8_t *)malloc(PUDN_PROBE_PREFIX_BYTES);
      ssize_t got = prefix != NULL ? pread(fd, prefix, PUDN_PROBE_PREFIX_BYTES, 0) : 0;

      if (got > 0 && pudn_mp4_probe_buf(prefix, (size_t)got, &ctx->mp4) == PUDN_PLAYER_OK) {
        ctx->media.is_faststart = ctx->mp4.is_faststart;
        ctx->media.duration_ms = ctx->mp4.duration_ms;
      }

      free(prefix);
    }

    free(path);
  }

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_open_file - open a local file or folder for verified reads
 *
 * SYNOPSIS
 *      pudn_stream_ctx *pudn_stream_open_file(const char *media_path,
 *                                             const char *pudn_path,
 *                                             uint32_t block_size);
 *
 * DESCRIPTION
 *      With pudn_path, media_path must hold exactly the files that descriptor
 *      names, and each block is checked against it when first read. Without one,
 *      media_path is published in memory first, using block_size.
 *
 * RETURN VALUE
 *      Returns an initialized pudn_stream_ctx pointer, or NULL on error.
 */
pudn_stream_ctx *pudn_stream_open_file(
  const char *media_path,
  const char *pudn_path,
  uint32_t block_size
) {
  struct stat st;

  if (media_path == NULL || stat(media_path, &st) != 0) {
    return NULL;
  }

  pudn_descriptor *desc = NULL;
  pudn_buf json = { NULL, 0u, 0u, 0 };
  int32_t rc;

  if (pudn_path != NULL) {
    rc = pudn_descriptor_load(pudn_path, &json.data, &json.len, &desc);
  } else {
    pudn_publish_options options = { block_size, NULL, NULL, NULL, NULL, NULL };

    rc = pudn_publish_build(media_path, &options, &desc);

    if (rc == PUDN_PLAYER_OK) {
      rc = pudn_descriptor_encode(desc, &json);
    }
  }

  if (rc != PUDN_PLAYER_OK) {
    pudn_buf_free(&json);
    pudn_descriptor_free(desc);

    return NULL;
  }

  pudn_stream_ctx *ctx = stream_new(desc, json.data, json.len);

  if (ctx != NULL && attach_local_files(ctx, media_path, S_ISDIR(st.st_mode)) != PUDN_PLAYER_OK) {
    pudn_stream_close(ctx);

    return NULL;
  }

  return ctx;
}

/*
 * NAME
 *      pudn_stream_open_descriptor - open a descriptor for on-demand streaming
 *
 * SYNOPSIS
 *      pudn_stream_ctx *pudn_stream_open_descriptor(const char *pudn_path,
 *                                                   pudn_block_provider_fn provider,
 *                                                   void *provider_ctx);
 *
 * DESCRIPTION
 *      Verifies the descriptor and exposes every file it names without needing
 *      the payload on disk. Blocks are fetched through provider as reads
 *      arrive, verified via SHA-256, and kept in the bounded LRU cache.
 *
 * RETURN VALUE
 *      Returns an initialized pudn_stream_ctx pointer, or NULL on error.
 */
pudn_stream_ctx *pudn_stream_open_descriptor(
  const char *pudn_path,
  pudn_block_provider_fn provider,
  void *provider_ctx
) {
  char *json = NULL;
  size_t len = 0u;
  pudn_descriptor *desc = NULL;

  if (pudn_descriptor_load(pudn_path, &json, &len, &desc) != PUDN_PLAYER_OK) {
    return NULL;
  }

  pudn_stream_ctx *ctx = stream_new(desc, json, len);

  pudn_stream_set_block_provider(ctx, provider, provider_ctx);

  return ctx;
}

/* As pudn_stream_open_descriptor(), over descriptor bytes already in memory */
pudn_stream_ctx *pudn_stream_open_memory(
  const char *json,
  size_t len,
  pudn_block_provider_fn provider,
  void *provider_ctx
) {
  pudn_descriptor *desc = NULL;

  if (pudn_descriptor_parse(json, len, &desc) != PUDN_PLAYER_OK) {
    return NULL;
  }

  char *copy = (char *)malloc(len + 1u);

  if (copy == NULL) {
    pudn_descriptor_free(desc);

    return NULL;
  }

  memcpy(copy, json, len);
  copy[len] = '\0';

  pudn_stream_ctx *ctx = stream_new(desc, copy, len);

  pudn_stream_set_block_provider(ctx, provider, provider_ctx);

  return ctx;
}

int32_t pudn_stream_block_span(const pudn_stream_ctx *ctx, uint32_t index, uint64_t *offset, uint32_t *length) {
  if (ctx == NULL || offset == NULL || length == NULL || index >= ctx->desc->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *offset = ctx->desc->offsets[index];
  *length = (uint32_t)expected_block_length(ctx, index);

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_set_block_provider - attach or clear the remote block fetcher
 */
void pudn_stream_set_block_provider(
  pudn_stream_ctx *ctx,
  pudn_block_provider_fn provider,
  void *provider_ctx
) {
  if (ctx == NULL) {
    return;
  }

  pthread_mutex_lock(&ctx->lock);
  ctx->provider = provider;
  ctx->provider_ctx = provider_ctx;
  pthread_mutex_unlock(&ctx->lock);
}

/*
 * NAME
 *      pudn_stream_mark_block_verified - mark a block verified by a background worker
 */
int32_t pudn_stream_mark_block_verified(pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->desc->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pthread_mutex_lock(&ctx->lock);

  if (ctx->verified_flags[index] == 0u) {
    ctx->verified_flags[index] = 1u;
    ctx->stats.verified_blocks++;
  }

  pthread_mutex_unlock(&ctx->lock);

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_close - release descriptors, LRU cache, and stream metadata
 *
 * SYNOPSIS
 *      void pudn_stream_close(pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Closes all open POSIX file descriptors and frees the bounded LRU cache,
 *      digest tables, subtitle track, and descriptor JSON. Safe with NULL.
 */
void pudn_stream_close(pudn_stream_ctx *ctx) {
  if (ctx == NULL) {
    return;
  }

  if (ctx->file_fds != NULL) {
    for (uint32_t i = 0; i < ctx->desc->file_count; ++i) {
      if (ctx->file_fds[i] >= 0) {
        close(ctx->file_fds[i]);
      }
    }

    free(ctx->file_fds);
  }

  if (ctx->lru_slots != NULL) {
    for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
      free(ctx->lru_slots[i].data);
    }

    free(ctx->lru_slots);
  }

  free(ctx->verified_flags);
  free(ctx->fault_inject_flags);
  free(ctx->share_link);
  pudn_descriptor_free(ctx->desc);
  free(ctx->descriptor_json);
  free(ctx->subtitle_vtt);
  pthread_mutex_destroy(&ctx->lock);
  free(ctx);
}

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

uint32_t pudn_stream_file_count(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->desc->file_count : 0u;
}

int32_t pudn_stream_get_file(const pudn_stream_ctx *ctx, uint32_t index, pudn_bundle_file *out) {
  if (ctx == NULL || out == NULL || index >= ctx->desc->file_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *out = ctx->desc->files[index];

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_stream_read_range - read and verify a byte range via LRU + pread()
 *
 * SYNOPSIS
 *      int32_t pudn_stream_read_range(pudn_stream_ctx *ctx, uint64_t offset,
 *                                     size_t length, uint8_t *out_buf,
 *                                     size_t *out_read);
 *
 * DESCRIPTION
 *      Maps [offset, offset + length) onto covering blocks, serves hits from
 *      the bounded LRU cache, and loads/verifies misses via pread() and
 *      libpudn_accel SHA-256. Refuses to expose any byte from tampered blocks.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on integrity/I/O error.
 */
int32_t pudn_stream_read_range(
  pudn_stream_ctx *ctx,
  uint64_t offset,
  size_t length,
  uint8_t *out_buf,
  size_t *out_read
) {
  if (ctx == NULL || out_buf == NULL || out_read == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pthread_mutex_lock(&ctx->lock);

  if (offset >= ctx->desc->total_bytes || length == 0u) {
    *out_read = 0u;
    pthread_mutex_unlock(&ctx->lock);

    return PUDN_PLAYER_OK;
  }

  size_t clamped = length;

  if ((uint64_t)clamped > ctx->desc->total_bytes - offset) {
    clamped = (size_t)(ctx->desc->total_bytes - offset);
  }

  if (ctx->last_end_offset > 0u && offset != ctx->last_end_offset) {
    ctx->stats.seek_count++;
  }

  uint32_t first = pudn_descriptor_block_at(ctx->desc, offset);
  uint32_t last = pudn_descriptor_block_at(ctx->desc, offset + clamped - 1u);
  size_t copied = 0u;

  for (uint32_t b = first; b <= last; ++b) {
    int slot_idx = lru_find_valid_slot(ctx, b);
    lru_block_slot *slot = NULL;

    if (slot_idx >= 0) {
      slot = &ctx->lru_slots[slot_idx];
    } else if (ctx->file_fds == NULL && ctx->provider == NULL) {
      *out_read = 0u;
      pthread_mutex_unlock(&ctx->lock);

      return PUDN_PLAYER_ERR_NET;
    } else if (ctx->file_fds == NULL) {
      /* Remote P2P mode: release mutex across network I/O and SHA-256 verify */
      pudn_block_provider_fn prov = ctx->provider;
      void *pctx = ctx->provider_ctx;
      char digest_copy[65];

      memcpy(digest_copy, ctx->desc->digests[b], 65u);

      size_t expect_len = expected_block_length(ctx, b);
      uint32_t bsz = ctx->desc->max_block_bytes;
      int fault = (ctx->fault_inject_flags[b] != 0u);

      pthread_mutex_unlock(&ctx->lock);

      uint8_t *tmp = (uint8_t *)malloc(bsz);
      size_t got = 0u;
      int32_t frc = (tmp != NULL) ? prov(pctx, b, digest_copy, tmp, bsz, &got) : PUDN_PLAYER_ERR_OOM;

      if (frc == PUDN_PLAYER_OK && fault && got > 0u) {
        tmp[0] ^= 0xFFu;
      }

      char actual[65];
      int valid = (frc == PUDN_PLAYER_OK && got == expect_len &&
                   compute_block_sha256_hex(tmp, got, actual) == PUDN_PLAYER_OK &&
                   memcmp(actual, digest_copy, 64u) == 0);

      pthread_mutex_lock(&ctx->lock);

      if (!valid) {
        free(tmp);
        ctx->stats.corrupt_rejected++;
        *out_read = 0u;
        pthread_mutex_unlock(&ctx->lock);

        return (frc == PUDN_PLAYER_OK) ? PUDN_PLAYER_ERR_INTEGRITY : frc;
      }

      slot = lru_insert_verified(ctx, b, tmp, got);
      free(tmp);

      if (slot == NULL) {
        *out_read = 0u;
        pthread_mutex_unlock(&ctx->lock);

        return PUDN_PLAYER_ERR_OOM;
      }
    } else {
      slot = lru_lookup_or_load(ctx, b);

      if (slot == NULL) {
        *out_read = 0u;
        pthread_mutex_unlock(&ctx->lock);

        return PUDN_PLAYER_ERR_INTEGRITY;
      }
    }

    uint64_t boff = ctx->desc->offsets[b];
    size_t start_in_blk = (offset > boff) ? (size_t)(offset - boff) : 0u;
    size_t avail = slot->length - start_in_blk;
    size_t need = clamped - copied;
    size_t take = need < avail ? need : avail;

    memcpy(out_buf + copied, slot->data + start_in_blk, take);
    copied += take;
  }

  ctx->last_end_offset = offset + copied;
  ctx->stats.bytes_streamed += copied;
  *out_read = copied;
  pthread_mutex_unlock(&ctx->lock);

  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_get_stats(const pudn_stream_ctx *ctx, pudn_stream_stats *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_stream_ctx *mctx = (pudn_stream_ctx *)ctx;

  pthread_mutex_lock(&mctx->lock);
  *out = ctx->stats;
  pthread_mutex_unlock(&mctx->lock);

  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_get_mp4_info(const pudn_stream_ctx *ctx, pudn_mp4_info *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *out = ctx->mp4;

  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_get_media_info(const pudn_stream_ctx *ctx, pudn_media_info *out) {
  if (ctx == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *out = ctx->media;

  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_block_digest_hex(const pudn_stream_ctx *ctx, uint32_t index, char out_hex[65]) {
  if (ctx == NULL || out_hex == NULL || index >= ctx->desc->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memcpy(out_hex, ctx->desc->digests[index], 65u);

  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_is_block_verified(const pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->desc->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_stream_ctx *mctx = (pudn_stream_ctx *)ctx;

  pthread_mutex_lock(&mctx->lock);

  int32_t v = (int32_t)ctx->verified_flags[index];

  pthread_mutex_unlock(&mctx->lock);

  return v;
}

const char *pudn_stream_share_link(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->share_link : "";
}

const char *pudn_stream_object_id(const pudn_stream_ctx *ctx) {
  return ctx != NULL ? ctx->desc->object_id : "";
}

const char *pudn_stream_descriptor_json(const pudn_stream_ctx *ctx) {
  return (ctx != NULL && ctx->descriptor_json != NULL) ? ctx->descriptor_json : "{}";
}

/*
 * NAME
 *      pudn_stream_corrupt_source_block_for_test - inject a tamper fault on block index
 *
 * SYNOPSIS
 *      int32_t pudn_stream_corrupt_source_block_for_test(pudn_stream_ctx *ctx,
 *                                                        uint32_t index);
 *
 * DESCRIPTION
 *      Evicts block index from the LRU cache and arms a byte-flip fault so
 *      subsequent reads verify that SHA-256 tamper rejection triggers cleanly.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_stream_corrupt_source_block_for_test(pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->desc->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pthread_mutex_lock(&ctx->lock);

  if (ctx->verified_flags[index] != 0u) {
    ctx->verified_flags[index] = 0u;
    ctx->stats.verified_blocks--;
  }

  ctx->fault_inject_flags[index] = 1u;

  for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
    if (ctx->lru_slots[i].valid && ctx->lru_slots[i].block_index == index) {
      ctx->lru_slots[i].valid = 0;
    }
  }

  pthread_mutex_unlock(&ctx->lock);

  return PUDN_PLAYER_OK;
}
