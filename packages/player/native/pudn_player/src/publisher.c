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

#define PUB_PROBE_BYTES 4096u
#define PUB_MAX_DEPTH 64u

typedef struct {
  char full_path[512];
  char rel_path[256];
  uint64_t size;
} scanned_file;

typedef struct {
  scanned_file *items;
  uint32_t count;
  uint32_t cap;
} file_list;

static int cmp_scanned_file(const void *a, const void *b) {
  const scanned_file *fa = (const scanned_file *)a;
  const scanned_file *fb = (const scanned_file *)b;
  return strcmp(fa->rel_path, fb->rel_path);
}

static int file_list_push(file_list *fl, const char *full_path, const char *rel_path, uint64_t sz) {
  if (fl->count >= PUDN_PLAYER_MAX_BUNDLE_FILES) {
    return PUDN_PLAYER_ERR_ARG;
  }
  if (fl->count == fl->cap) {
    uint32_t ncap = fl->cap == 0u ? 16u : fl->cap * 2u;
    scanned_file *next = (scanned_file *)realloc(fl->items, (size_t)ncap * sizeof(scanned_file));
    if (next == NULL) {
      return PUDN_PLAYER_ERR_OOM;
    }
    fl->items = next;
    fl->cap = ncap;
  }
  scanned_file *slot = &fl->items[fl->count++];
  snprintf(slot->full_path, sizeof(slot->full_path), "%s", full_path);
  snprintf(slot->rel_path, sizeof(slot->rel_path), "%s", rel_path);
  slot->size = sz;
  return PUDN_PLAYER_OK;
}

static int scan_recursive(file_list *fl, const char *base_dir, const char *rel_prefix, uint32_t depth) {
  if (depth >= PUB_MAX_DEPTH) {
    return PUDN_PLAYER_ERR_ARG;
  }
  DIR *dir = opendir(base_dir);
  if (dir == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  struct dirent *ent;
  while ((ent = readdir(dir)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0 || ent->d_name[0] == '.') {
      continue;
    }
    char full[512];
    char rel[256];
    snprintf(full, sizeof(full), "%s/%s", base_dir, ent->d_name);
    if (rel_prefix[0] == '\0') {
      snprintf(rel, sizeof(rel), "%s", ent->d_name);
    } else {
      snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
    }
    /* Use lstat so symlinks, FIFOs, and device nodes are never followed (CWE-59/674) */
    struct stat st;
    if (lstat(full, &st) != 0) {
      continue;
    }
    if (S_ISLNK(st.st_mode)) {
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      int rc = scan_recursive(fl, full, rel, depth + 1u);
      if (rc != PUDN_PLAYER_OK) {
        closedir(dir);
        return rc;
      }
    } else if (S_ISREG(st.st_mode)) {
      int rc = file_list_push(fl, full, rel, (uint64_t)st.st_size);
      if (rc != PUDN_PLAYER_OK) {
        closedir(dir);
        return rc;
      }
    }
  }
  closedir(dir);
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_publish_path - stream-publish a file or directory in constant RAM
 *
 * SYNOPSIS
 *      int32_t pudn_publish_path(const char *input_path,
 *                                const char *out_pudn_path,
 *                                uint32_t block_size,
 *                                pudn_publish_result *out);
 *
 * DESCRIPTION
 *      Scans input_path (regular file or directory), probes each file prefix
 *      via the media factory table, streams through all files using a single
 *      block_size staging buffer (O(1) RAM regardless of file size), computes
 *      SHA-256 block digests and canonical Merkle root via libpudn_accel, and
 *      writes a portable .pudn descriptor JSON to out_pudn_path.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_publish_path(
  const char *input_path,
  const char *out_pudn_path,
  uint32_t block_size,
  pudn_publish_result *out
) {
  if (input_path == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  if (block_size == 0u) {
    block_size = PUDN_PLAYER_DEFAULT_BLOCK_BYTES;
  }
  memset(out, 0, sizeof(*out));

  struct stat st;
  if (lstat(input_path, &st) != 0) {
    return PUDN_PLAYER_ERR_IO;
  }

  file_list fl = { NULL, 0u, 0u };
  int rc = PUDN_PLAYER_OK;
  if (S_ISDIR(st.st_mode)) {
    rc = scan_recursive(&fl, input_path, "", 0u);
    if (rc == PUDN_PLAYER_OK && fl.count > 1u) {
      qsort(fl.items, fl.count, sizeof(scanned_file), cmp_scanned_file);
    }
  } else if (S_ISREG(st.st_mode)) {
    const char *slash = strrchr(input_path, '/');
    const char *bname = slash != NULL ? slash + 1 : input_path;
    rc = file_list_push(&fl, input_path, bname, (uint64_t)st.st_size);
  } else {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (rc != PUDN_PLAYER_OK || fl.count == 0u) {
    free(fl.items);
    return rc != PUDN_PLAYER_OK ? rc : PUDN_PLAYER_ERR_IO;
  }

  uint64_t total_bytes = 0u;
  for (uint32_t i = 0; i < fl.count; ++i) {
    total_bytes += fl.items[i].size;
  }
  uint32_t block_count = total_bytes == 0u ? 1u : (uint32_t)((total_bytes + block_size - 1u) / block_size);
  if (block_count > PUDN_PLAYER_MAX_BLOCKS) {
    free(fl.items);
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_bundle_file *entries = (pudn_bundle_file *)calloc(fl.count, sizeof(pudn_bundle_file));
  char (*block_hex)[65] = (char (*)[65])malloc((size_t)block_count * 65u);
  uint8_t *blk_buf = (uint8_t *)malloc(block_size);
  uint8_t probe_buf[PUB_PROBE_BYTES];
  if (entries == NULL || block_hex == NULL || blk_buf == NULL) {
    free(blk_buf);
    free(block_hex);
    free(entries);
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }

  /* Stream through all files in constant block_size RAM */
  uint64_t logical_cursor = 0u;
  size_t fill = 0u;
  uint32_t blk_idx = 0u;

  for (uint32_t i = 0; i < fl.count; ++i) {
    FILE *fp = fopen(fl.items[i].full_path, "rb");
    if (fp == NULL) {
      free(blk_buf);
      free(block_hex);
      free(entries);
      free(fl.items);
      return PUDN_PLAYER_ERR_IO;
    }

    size_t prd = fread(probe_buf, 1u, sizeof(probe_buf), fp);
    pudn_media_info minfo;
    (void)pudn_media_probe_buf(probe_buf, prd, fl.items[i].rel_path, &minfo);
    entries[i].index = i;
    entries[i].offset = logical_cursor;
    entries[i].length = fl.items[i].size;
    entries[i].kind = minfo.kind;
    entries[i].browser_playable = minfo.browser_playable;
    snprintf(entries[i].rel_path, sizeof(entries[i].rel_path), "%s", fl.items[i].rel_path);
    snprintf(entries[i].mime_type, sizeof(entries[i].mime_type), "%s", minfo.mime_type);
    snprintf(entries[i].container, sizeof(entries[i].container), "%s", minfo.container);
    logical_cursor += fl.items[i].size;

    rewind(fp);
    for (;;) {
      size_t space = block_size - fill;
      size_t rd = fread(blk_buf + fill, 1u, space, fp);
      if (rd == 0u) {
        break;
      }
      fill += rd;
      if (fill == block_size) {
        if (pudn_secure_sha256_hex(blk_buf, block_size, block_hex[blk_idx++]) != PUDN_PLAYER_OK) {
          fclose(fp);
          free(blk_buf);
          free(block_hex);
          free(entries);
          free(fl.items);
          return PUDN_PLAYER_ERR_INTEGRITY;
        }
        fill = 0u;
      }
    }
    fclose(fp);
  }

  if (fill > 0u || blk_idx == 0u) {
    if (pudn_secure_sha256_hex(blk_buf, fill, block_hex[blk_idx++]) != PUDN_PLAYER_OK) {
      free(blk_buf);
      free(block_hex);
      free(entries);
      free(fl.items);
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
  }
  free(blk_buf);

  /* Reduce all 64-byte lowercase hex leaf digests into a canonical SHA-256 Merkle root */
  static const char HEX[17] = "0123456789abcdef";
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(blk_idx * 64u));
  if (sa == NULL) {
    free(block_hex);
    free(entries);
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }
  for (uint32_t i = 0; i < blk_idx; ++i) {
    memcpy(sa + (size_t)i * 64u, block_hex[i], 64u);
  }
  if (pudn_accel_merkle_root_batch((int32_t)blk_idx) != PUDN_RC_OK) {
    free(block_hex);
    free(entries);
    free(fl.items);
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  for (int i = 0; i < 32; ++i) {
    int32_t b = pudn_accel_output_byte(i);
    out->merkle_root[i * 2] = HEX[(b >> 4) & 0x0F];
    out->merkle_root[i * 2 + 1] = HEX[b & 0x0F];
  }
  out->merkle_root[64] = '\0';

  snprintf(out->object_id, sizeof(out->object_id), "pudn:obj:v1:sha256-v1:%s", out->merkle_root);
  snprintf(out->share_link, sizeof(out->share_link), "pudn://v1/%s?root=%s", out->object_id, out->merkle_root);
  out->total_bytes = total_bytes;
  out->block_count = blk_idx;
  out->file_count = fl.count;

  if (out_pudn_path != NULL) {
    FILE *dfp = fopen(out_pudn_path, "wb");
    if (dfp == NULL) {
      free(block_hex);
      free(entries);
      free(fl.items);
      return PUDN_PLAYER_ERR_IO;
    }
    fprintf(
      dfp,
      "{\"formatVersion\":1,\"protocolVersion\":1,\"objectId\":\"%s\",\"merkleRoot\":\"%s\","
      "\"totalSize\":%llu,\"blockSize\":%u,\"blockCount\":%u,\"files\":[",
      out->object_id, out->merkle_root, (unsigned long long)total_bytes, block_size, blk_idx
    );
    for (uint32_t i = 0; i < fl.count; ++i) {
      fprintf(
        dfp,
        "%s{\"index\":%u,\"path\":\"%s\",\"offset\":%llu,\"length\":%llu,\"kind\":\"%s\",\"mimeType\":\"%s\",\"container\":\"%s\"}",
        i == 0u ? "" : ",", entries[i].index, entries[i].rel_path,
        (unsigned long long)entries[i].offset, (unsigned long long)entries[i].length,
        pudn_media_kind_name(entries[i].kind), entries[i].mime_type, entries[i].container
      );
    }
    fprintf(dfp, "],\"blocks\":[");
    for (uint32_t i = 0; i < blk_idx; ++i) {
      uint64_t off = (uint64_t)i * (uint64_t)block_size;
      uint64_t blen = total_bytes > off ? (total_bytes - off) : 0u;
      if (blen > block_size) {
        blen = block_size;
      }
      fprintf(
        dfp,
        "%s{\"index\":%u,\"offset\":%llu,\"length\":%llu,\"digestHex\":\"%s\"}",
        i == 0u ? "" : ",", i, (unsigned long long)off, (unsigned long long)blen, block_hex[i]
      );
    }
    fprintf(dfp, "]}\n");
    fclose(dfp);
  }

  free(block_hex);
  free(entries);
  free(fl.items);
  return PUDN_PLAYER_OK;
}
