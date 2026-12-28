/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define PUDN_LRU_CACHE_SLOTS 256u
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
  int *file_fds;                 /* Open POSIX O_RDONLY descriptors for pread() */
  uint64_t total_bytes;
  uint32_t block_size;
  uint32_t block_count;
  char (*expected_digests)[65];  /* Canonical SHA-256 hex per block */
  uint8_t *verified_flags;       /* 1 once block passes SHA-256 verification */
  uint8_t *fault_inject_flags;   /* Adversarial test hook: flips byte 0 on read */
  lru_block_slot *lru_slots;     /* Fixed-capacity bounded LRU block cache */
  uint32_t lru_capacity;
  uint64_t lru_clock;
  uint64_t last_end_offset;      /* Tracks sequential vs seek reads */
  pudn_stream_stats stats;
  pudn_mp4_info mp4;
  pudn_media_info media;
  pudn_bundle_file *files;
  uint32_t file_count;
  pudn_block_provider_fn provider;
  void *provider_ctx;
  char object_id[160];
  char share_link[384];
  char *descriptor_json;
  char *subtitle_vtt;
};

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
    if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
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

static int compute_block_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
  return pudn_secure_sha256_hex(data, len, out_hex);
}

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

static uint64_t extract_json_u64(const char *json, const char *key, uint64_t fallback) {
  if (json == NULL || key == NULL) {
    return fallback;
  }
  char pat[64];
  snprintf(pat, sizeof(pat), "\"%s\"", key);
  const char *hit = strstr(json, pat);
  if (hit == NULL) {
    return fallback;
  }
  const char *colon = strchr(hit + strlen(pat), ':');
  if (colon == NULL) {
    return fallback;
  }
  const char *p = colon + 1;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
    ++p;
  }
  if (*p < '0' || *p > '9') {
    return fallback;
  }
  return (uint64_t)strtoull(p, NULL, 10);
}

static int parse_descriptor_blocks_into(
  const char *json,
  char (*digests)[65],
  uint32_t expected_count
) {
  const char *arr = strstr(json, "\"blocks\"");
  if (arr == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  const char *p = arr;
  uint32_t found = 0u;
  while (found < expected_count) {
    const char *key = strstr(p, "\"digestHex\"");
    if (key == NULL) {
      break;
    }
    const char *colon = strchr(key + 11, ':');
    if (colon == NULL) {
      break;
    }
    const char *q1 = strchr(colon + 1, '"');
    if (q1 == NULL) {
      break;
    }
    const char *q2 = strchr(q1 + 1, '"');
    if (q2 == NULL || (size_t)(q2 - (q1 + 1)) != 64u) {
      break;
    }
    memcpy(digests[found], q1 + 1, 64u);
    digests[found][64] = '\0';
    ++found;
    p = q2 + 1;
  }
  return (found == expected_count) ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG;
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

static size_t expected_block_length(const pudn_stream_ctx *ctx, uint32_t bidx) {
  uint64_t boff = (uint64_t)bidx * (uint64_t)ctx->block_size;
  if (boff >= ctx->total_bytes) {
    return 0u;
  }
  uint64_t rem = ctx->total_bytes - boff;
  return (rem > (uint64_t)ctx->block_size) ? (size_t)ctx->block_size : (size_t)rem;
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
    slot->data = (uint8_t *)malloc(ctx->block_size);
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
  for (uint32_t i = 0; i < ctx->file_count && copied < len; ++i) {
    uint64_t fstart = ctx->files[i].offset;
    uint64_t fend = fstart + ctx->files[i].length;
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
  /* Check bounded LRU cache first */
  uint32_t victim = 0u;
  uint64_t oldest_tick = UINT64_MAX;
  for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
    if (ctx->lru_slots[i].valid && ctx->lru_slots[i].block_index == bidx) {
      ctx->lru_slots[i].last_used_tick = ++ctx->lru_clock;
      ctx->stats.cache_hits++;
      return &ctx->lru_slots[i];
    }
    if (!ctx->lru_slots[i].valid) {
      victim = i;
      oldest_tick = 0u;
    } else if (ctx->lru_slots[i].last_used_tick < oldest_tick) {
      oldest_tick = ctx->lru_slots[i].last_used_tick;
      victim = i;
    }
  }

  uint64_t boff = (uint64_t)bidx * (uint64_t)ctx->block_size;
  size_t blen = (size_t)(ctx->total_bytes - boff);
  if (blen > ctx->block_size) {
    blen = ctx->block_size;
  }
  lru_block_slot *slot = &ctx->lru_slots[victim];
  if (slot->data == NULL) {
    slot->data = (uint8_t *)malloc(ctx->block_size);
    if (slot->data == NULL) {
      return NULL;
    }
  }
  if (pread_logical_range(ctx, boff, blen, slot->data) != PUDN_PLAYER_OK) {
    return NULL;
  }
  if (ctx->fault_inject_flags[bidx] != 0u && blen > 0u) {
    slot->data[0] ^= 0xFFu;
  }

  char actual[65];
  if (compute_block_sha256_hex(slot->data, blen, actual) != PUDN_PLAYER_OK ||
      memcmp(actual, ctx->expected_digests[bidx], 64u) != 0) {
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

/*
 * NAME
 *      pudn_stream_open_file - open a file or folder with constant-RAM pread()
 *
 * SYNOPSIS
 *      pudn_stream_ctx *pudn_stream_open_file(const char *media_path,
 *                                             const char *pudn_path,
 *                                             uint32_t block_size);
 *
 * DESCRIPTION
 *      Opens media_path (regular file or directory bundle) using POSIX file
 *      descriptors and a bounded LRU block cache so resident memory remains
 *      constant regardless of object size. Streams through a single block
 *      buffer to index canonical SHA-256 block digests, auto-attaches bundled
 *      subtitles, and optionally loads descriptor metadata from pudn_path.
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
  pthread_mutex_init(&ctx->lock, NULL);
  ctx->lru_capacity = PUDN_LRU_CACHE_SLOTS;
  ctx->lru_slots = (lru_block_slot *)calloc(ctx->lru_capacity, sizeof(lru_block_slot));
  if (ctx->lru_slots == NULL) {
    pudn_stream_close(ctx);
    return NULL;
  }

  uint8_t *prefix_buf = (uint8_t *)malloc(PUDN_PROBE_PREFIX_BYTES);
  if (prefix_buf == NULL) {
    pudn_stream_close(ctx);
    return NULL;
  }

  if (S_ISDIR(path_st.st_mode)) {
    dir_entry_item *items = NULL;
    uint32_t count = 0u;
    if (collect_dir_files(media_path, &items, &count) != PUDN_PLAYER_OK) {
      free(prefix_buf);
      pudn_stream_close(ctx);
      return NULL;
    }
    ctx->files = (pudn_bundle_file *)calloc(count, sizeof(pudn_bundle_file));
    ctx->file_fds = (int *)malloc((size_t)count * sizeof(int));
    if (ctx->files == NULL || ctx->file_fds == NULL) {
      free(items);
      free(prefix_buf);
      pudn_stream_close(ctx);
      return NULL;
    }
    for (uint32_t i = 0; i < count; ++i) {
      ctx->file_fds[i] = -1;
    }
    ctx->file_count = count;

    uint64_t cursor = 0u;
    int primary_picked = 0;
    for (uint32_t i = 0; i < count; ++i) {
      int fd = open(items[i].full, O_RDONLY | O_NOFOLLOW);
      if (fd < 0) {
        free(items);
        free(prefix_buf);
        pudn_stream_close(ctx);
        return NULL;
      }
      ctx->file_fds[i] = fd;
      size_t pwant = items[i].size < PUDN_PROBE_PREFIX_BYTES ? (size_t)items[i].size : PUDN_PROBE_PREFIX_BYTES;
      ssize_t prd = pwant > 0u ? pread(fd, prefix_buf, pwant, 0) : 0;
      pudn_media_info minfo;
      (void)pudn_media_probe_buf(prefix_buf, prd > 0 ? (size_t)prd : 0u, items[i].rel, &minfo);
      minfo.file_size = items[i].size;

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
    ctx->total_bytes = cursor;
    free(items);
  } else {
    int fd = open(media_path, O_RDONLY);
    if (fd < 0 || path_st.st_size <= 0) {
      if (fd >= 0) {
        close(fd);
      }
      free(prefix_buf);
      pudn_stream_close(ctx);
      return NULL;
    }
    ctx->files = (pudn_bundle_file *)calloc(1u, sizeof(pudn_bundle_file));
    ctx->file_fds = (int *)malloc(sizeof(int));
    if (ctx->files == NULL || ctx->file_fds == NULL) {
      close(fd);
      free(prefix_buf);
      pudn_stream_close(ctx);
      return NULL;
    }
    ctx->file_fds[0] = fd;
    ctx->file_count = 1u;
    ctx->total_bytes = (uint64_t)path_st.st_size;

    size_t pwant = ctx->total_bytes < PUDN_PROBE_PREFIX_BYTES ? (size_t)ctx->total_bytes : PUDN_PROBE_PREFIX_BYTES;
    ssize_t prd = pread(fd, prefix_buf, pwant, 0);
    (void)pudn_media_probe_buf(prefix_buf, prd > 0 ? (size_t)prd : 0u, media_path, &ctx->media);
    ctx->media.file_size = ctx->total_bytes;
    if (strcmp(ctx->media.container, "mp4") == 0 ||
        strcmp(ctx->media.container, "mov") == 0 ||
        strcmp(ctx->media.container, "m4a") == 0) {
      (void)pudn_mp4_probe_buf(prefix_buf, prd > 0 ? (size_t)prd : 0u, &ctx->mp4);
    }

    ctx->files[0].index = 0u;
    ctx->files[0].offset = 0u;
    ctx->files[0].length = ctx->total_bytes;
    ctx->files[0].kind = ctx->media.kind;
    ctx->files[0].browser_playable = ctx->media.browser_playable;
    snprintf(ctx->files[0].rel_path, sizeof(ctx->files[0].rel_path), "%s", ctx->media.filename);
    snprintf(ctx->files[0].mime_type, sizeof(ctx->files[0].mime_type), "%s", ctx->media.mime_type);
    snprintf(ctx->files[0].container, sizeof(ctx->files[0].container), "%s", ctx->media.container);
  }
  free(prefix_buf);

  ctx->block_size = block_size;
  ctx->block_count = (uint32_t)((ctx->total_bytes + block_size - 1u) / block_size);
  if (ctx->block_count == 0u || ctx->block_count > PUDN_PLAYER_MAX_BLOCKS) {
    pudn_stream_close(ctx);
    return NULL;
  }

  ctx->expected_digests = (char (*)[65])calloc(ctx->block_count, 65u);
  ctx->verified_flags = (uint8_t *)calloc(ctx->block_count, 1u);
  ctx->fault_inject_flags = (uint8_t *)calloc(ctx->block_count, 1u);
  uint8_t *scan_buf = (uint8_t *)malloc(block_size);
  if (ctx->expected_digests == NULL || ctx->verified_flags == NULL ||
      ctx->fault_inject_flags == NULL || scan_buf == NULL) {
    free(scan_buf);
    pudn_stream_close(ctx);
    return NULL;
  }

  /* Constant-RAM single-block scan to index canonical block digests */
  for (uint32_t i = 0; i < ctx->block_count; ++i) {
    uint64_t off = (uint64_t)i * (uint64_t)block_size;
    size_t blen = (size_t)(ctx->total_bytes - off);
    if (blen > block_size) {
      blen = block_size;
    }
    if (pread_logical_range(ctx, off, blen, scan_buf) != PUDN_PLAYER_OK ||
        compute_block_sha256_hex(scan_buf, blen, ctx->expected_digests[i]) != PUDN_PLAYER_OK) {
      free(scan_buf);
      pudn_stream_close(ctx);
      return NULL;
    }
  }
  free(scan_buf);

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
 *      pudn_stream_open_descriptor - open a remote .pudn descriptor for on-demand streaming
 *
 * SYNOPSIS
 *      pudn_stream_ctx *pudn_stream_open_descriptor(const char *pudn_path,
 *                                                   pudn_block_provider_fn provider,
 *                                                   void *provider_ctx);
 *
 * DESCRIPTION
 *      Loads object metadata, canonical block digests, and primary media info
 *      from a portable .pudn descriptor without requiring the payload on local
 *      disk. Missing blocks are fetched on demand through provider as HTTP 206
 *      Range reads or seeks arrive, verified via SHA-256, and cached inside the
 *      bounded LRU pool.
 *
 * RETURN VALUE
 *      Returns an initialized pudn_stream_ctx pointer, or NULL on error.
 */
pudn_stream_ctx *pudn_stream_open_descriptor(
  const char *pudn_path,
  pudn_block_provider_fn provider,
  void *provider_ctx
) {
  if (pudn_path == NULL) {
    return NULL;
  }
  FILE *dfp = fopen(pudn_path, "rb");
  if (dfp == NULL) {
    return NULL;
  }
  if (fseek(dfp, 0, SEEK_END) != 0) {
    fclose(dfp);
    return NULL;
  }
  long dsz = ftell(dfp);
  if (dsz <= 0 || fseek(dfp, 0, SEEK_SET) != 0) {
    fclose(dfp);
    return NULL;
  }
  char *json = (char *)malloc((size_t)dsz + 1u);
  if (json == NULL) {
    fclose(dfp);
    return NULL;
  }
  size_t drd = fread(json, 1u, (size_t)dsz, dfp);
  fclose(dfp);
  json[drd] = '\0';

  uint64_t total_size = extract_json_u64(json, "totalSize", 0u);
  uint64_t block_size_u64 = extract_json_u64(json, "blockSize", PUDN_PLAYER_DEFAULT_BLOCK_BYTES);
  uint64_t block_count_u64 = extract_json_u64(json, "blockCount", 0u);
  if (block_size_u64 == 0u || block_size_u64 > (16u * 1024u * 1024u) ||
      block_count_u64 == 0u || block_count_u64 > PUDN_PLAYER_MAX_BLOCKS) {
    free(json);
    return NULL;
  }
  if (total_size > 0u) {
    if (block_count_u64 > (UINT64_MAX / block_size_u64)) {
      free(json);
      return NULL;
    }
    uint64_t max_total = block_count_u64 * block_size_u64;
    uint64_t min_total = (block_count_u64 - 1u) * block_size_u64 + 1u;
    if (total_size > max_total || total_size < min_total) {
      free(json);
      return NULL;
    }
  }

  pudn_stream_ctx *ctx = (pudn_stream_ctx *)calloc(1u, sizeof(*ctx));
  if (ctx == NULL) {
    free(json);
    return NULL;
  }
  pthread_mutex_init(&ctx->lock, NULL);
  ctx->descriptor_json = json;
  ctx->total_bytes = total_size;
  ctx->block_size = (uint32_t)block_size_u64;
  ctx->block_count = (uint32_t)block_count_u64;
  ctx->provider = provider;
  ctx->provider_ctx = provider_ctx;
  ctx->lru_capacity = PUDN_LRU_CACHE_SLOTS;
  ctx->lru_slots = (lru_block_slot *)calloc(ctx->lru_capacity, sizeof(lru_block_slot));
  ctx->expected_digests = (char (*)[65])calloc(ctx->block_count, 65u);
  ctx->verified_flags = (uint8_t *)calloc(ctx->block_count, 1u);
  ctx->fault_inject_flags = (uint8_t *)calloc(ctx->block_count, 1u);
  if (ctx->lru_slots == NULL || ctx->expected_digests == NULL ||
      ctx->verified_flags == NULL || ctx->fault_inject_flags == NULL ||
      parse_descriptor_blocks_into(json, ctx->expected_digests, ctx->block_count) != PUDN_PLAYER_OK) {
    pudn_stream_close(ctx);
    return NULL;
  }

  char merkle_root[96] = "0000000000000000000000000000000000000000000000000000000000000000";
  extract_json_str(json, "objectId", ctx->object_id, sizeof(ctx->object_id));
  extract_json_str(json, "merkleRoot", merkle_root, sizeof(merkle_root));
  if (ctx->object_id[0] == '\0') {
    snprintf(ctx->object_id, sizeof(ctx->object_id), "pudn:obj:v1:sha256-v1:%.64s", ctx->expected_digests[0]);
  }
  snprintf(ctx->share_link, sizeof(ctx->share_link), "pudn://v1/%s?root=%s", ctx->object_id, merkle_root);

  /* Populate primary media metadata from the descriptor's first file entry */
  char fname[256] = "stream.bin";
  char mime[64] = "application/octet-stream";
  char container[16] = "bin";
  char kind_str[32] = "binary";
  const char *files_sec = strstr(json, "\"files\"");
  if (files_sec != NULL) {
    extract_json_str(files_sec, "path", fname, sizeof(fname));
    extract_json_str(files_sec, "mimeType", mime, sizeof(mime));
    extract_json_str(files_sec, "container", container, sizeof(container));
    extract_json_str(files_sec, "kind", kind_str, sizeof(kind_str));
  }
  pudn_media_info probe_fallback;
  memset(&probe_fallback, 0, sizeof(probe_fallback));
  (void)pudn_media_probe_buf(NULL, 0u, fname, &probe_fallback);
  snprintf(ctx->media.filename, sizeof(ctx->media.filename), "%s", fname);
  snprintf(ctx->media.mime_type, sizeof(ctx->media.mime_type), "%s", mime);
  snprintf(ctx->media.container, sizeof(ctx->media.container), "%s", container);
  ctx->media.kind = probe_fallback.kind;
  ctx->media.browser_playable = probe_fallback.browser_playable;
  ctx->media.file_size = ctx->total_bytes;
  ctx->media.is_faststart = 1;
  if (strcmp(kind_str, "video") == 0) {
    ctx->media.kind = PUDN_MEDIA_VIDEO;
    ctx->media.browser_playable = (strcmp(container, "mp4") == 0 || strcmp(container, "webm") == 0 || strcmp(container, "ogg") == 0) ? 1 : 0;
  } else if (strcmp(kind_str, "audio") == 0) {
    ctx->media.kind = PUDN_MEDIA_AUDIO;
    ctx->media.browser_playable = 1;
  } else if (strcmp(kind_str, "image") == 0) {
    ctx->media.kind = PUDN_MEDIA_IMAGE;
    ctx->media.browser_playable = 1;
  } else if (strcmp(kind_str, "document") == 0) {
    ctx->media.kind = PUDN_MEDIA_DOCUMENT;
    ctx->media.browser_playable = (strcmp(container, "pdf") == 0) ? 1 : 0;
  }

  ctx->files = (pudn_bundle_file *)calloc(1u, sizeof(pudn_bundle_file));
  if (ctx->files != NULL) {
    ctx->file_count = 1u;
    ctx->files[0].index = 0u;
    ctx->files[0].offset = 0u;
    ctx->files[0].length = ctx->total_bytes;
    ctx->files[0].kind = ctx->media.kind;
    ctx->files[0].browser_playable = ctx->media.browser_playable;
    snprintf(ctx->files[0].rel_path, sizeof(ctx->files[0].rel_path), "%s", ctx->media.filename);
    snprintf(ctx->files[0].mime_type, sizeof(ctx->files[0].mime_type), "%s", ctx->media.mime_type);
    snprintf(ctx->files[0].container, sizeof(ctx->files[0].container), "%s", ctx->media.container);
  }

  ctx->stats.total_bytes = ctx->total_bytes;
  ctx->stats.block_count = ctx->block_count;
  ctx->stats.block_size = ctx->block_size;
  return ctx;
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
  if (ctx == NULL || index >= ctx->block_count) {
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
    for (uint32_t i = 0; i < ctx->file_count; ++i) {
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
  free(ctx->expected_digests);
  free(ctx->verified_flags);
  free(ctx->fault_inject_flags);
  free(ctx->files);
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
  if (offset >= ctx->total_bytes || length == 0u) {
    *out_read = 0u;
    pthread_mutex_unlock(&ctx->lock);
    return PUDN_PLAYER_OK;
  }
  size_t clamped = length;
  if ((uint64_t)clamped > ctx->total_bytes - offset) {
    clamped = (size_t)(ctx->total_bytes - offset);
  }
  if (ctx->last_end_offset > 0u && offset != ctx->last_end_offset) {
    ctx->stats.seek_count++;
  }

  uint32_t first = (uint32_t)(offset / ctx->block_size);
  uint32_t last = (uint32_t)((offset + clamped - 1u) / ctx->block_size);
  size_t copied = 0u;

  for (uint32_t b = first; b <= last; ++b) {
    int slot_idx = lru_find_valid_slot(ctx, b);
    lru_block_slot *slot = NULL;
    if (slot_idx >= 0) {
      slot = &ctx->lru_slots[slot_idx];
    } else if (ctx->provider != NULL && ctx->file_fds == NULL) {
      /* Remote P2P mode: release mutex across network I/O and SHA-256 verify */
      pudn_block_provider_fn prov = ctx->provider;
      void *pctx = ctx->provider_ctx;
      char digest_copy[65];
      memcpy(digest_copy, ctx->expected_digests[b], 65u);
      size_t expect_len = expected_block_length(ctx, b);
      uint32_t bsz = ctx->block_size;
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
    uint64_t boff = (uint64_t)b * (uint64_t)ctx->block_size;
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
  if (ctx == NULL || out_hex == NULL || index >= ctx->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memcpy(out_hex, ctx->expected_digests[index], 65u);
  return PUDN_PLAYER_OK;
}

int32_t pudn_stream_is_block_verified(const pudn_stream_ctx *ctx, uint32_t index) {
  if (ctx == NULL || index >= ctx->block_count) {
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
  return ctx != NULL ? ctx->object_id : "";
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
  if (ctx == NULL || index >= ctx->block_count) {
    return PUDN_PLAYER_ERR_ARG;
  }
  ctx->verified_flags[index] = 0u;
  ctx->fault_inject_flags[index] = 1u;
  for (uint32_t i = 0; i < ctx->lru_capacity; ++i) {
    if (ctx->lru_slots[i].valid && ctx->lru_slots[i].block_index == index) {
      ctx->lru_slots[i].valid = 0;
    }
  }
  return PUDN_PLAYER_OK;
}
