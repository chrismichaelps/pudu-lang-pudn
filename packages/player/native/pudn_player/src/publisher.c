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

static int scan_recursive(file_list *fl, const char *base_dir, const char *rel_prefix) {
  DIR *dir = opendir(base_dir);
  if (dir == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  struct dirent *ent;
  while ((ent = readdir(dir)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
      continue;
    }
    if (ent->d_name[0] == '.') {
      continue; /* Skip hidden metadata files such as .DS_Store */
    }
    char full[512];
    char rel[256];
    snprintf(full, sizeof(full), "%s/%s", base_dir, ent->d_name);
    if (rel_prefix[0] == '\0') {
      snprintf(rel, sizeof(rel), "%s", ent->d_name);
    } else {
      snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
    }
    struct stat st;
    if (stat(full, &st) != 0) {
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      int rc = scan_recursive(fl, full, rel);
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

static int sha256_bytes_hex(const uint8_t *data, size_t len, uint8_t out_raw[32], char out_hex[65]) {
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
    out_raw[i] = (uint8_t)b;
    out_hex[i * 2] = HEX[(b >> 4) & 0x0F];
    out_hex[i * 2 + 1] = HEX[b & 0x0F];
  }
  out_hex[64] = '\0';
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_publish_path - publish a file or directory into a .pudn descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_publish_path(const char *input_path,
 *                                const char *out_pudn_path,
 *                                uint32_t block_size,
 *                                pudn_publish_result *out);
 *
 * DESCRIPTION
 *      Inspects input_path (either a single regular file or a directory tree),
 *      classifies every entry via the media factory prober, concatenates the
 *      canonical byte stream, hashes all blocks with SHA-256 via libpudn_accel,
 *      reduces the Merkle root, and writes a portable .pudn JSON descriptor to
 *      out_pudn_path (when non-NULL). Populates object_id, merkle_root, and the
 *      pudn://v1 share_link in out.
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
  if (stat(input_path, &st) != 0) {
    return PUDN_PLAYER_ERR_IO;
  }

  file_list fl = { NULL, 0u, 0u };
  int rc = PUDN_PLAYER_OK;
  if (S_ISDIR(st.st_mode)) {
    rc = scan_recursive(&fl, input_path, "");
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
  uint8_t *concat = total_bytes > 0u ? (uint8_t *)malloc((size_t)total_bytes) : NULL;
  if (total_bytes > 0u && concat == NULL) {
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }

  pudn_bundle_file *entries = (pudn_bundle_file *)calloc(fl.count, sizeof(pudn_bundle_file));
  if (entries == NULL) {
    free(concat);
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }

  uint64_t cursor = 0u;
  for (uint32_t i = 0; i < fl.count; ++i) {
    FILE *fp = fopen(fl.items[i].full_path, "rb");
    if (fp == NULL) {
      free(entries);
      free(concat);
      free(fl.items);
      return PUDN_PLAYER_ERR_IO;
    }
    if (fl.items[i].size > 0u && fread(concat + cursor, 1u, (size_t)fl.items[i].size, fp) != (size_t)fl.items[i].size) {
      fclose(fp);
      free(entries);
      free(concat);
      free(fl.items);
      return PUDN_PLAYER_ERR_IO;
    }
    fclose(fp);

    pudn_media_info minfo;
    (void)pudn_media_probe_buf(concat + cursor, (size_t)fl.items[i].size, fl.items[i].rel_path, &minfo);
    entries[i].index = i;
    entries[i].offset = cursor;
    entries[i].length = fl.items[i].size;
    entries[i].kind = minfo.kind;
    entries[i].browser_playable = minfo.browser_playable;
    snprintf(entries[i].rel_path, sizeof(entries[i].rel_path), "%s", fl.items[i].rel_path);
    snprintf(entries[i].mime_type, sizeof(entries[i].mime_type), "%s", minfo.mime_type);
    snprintf(entries[i].container, sizeof(entries[i].container), "%s", minfo.container);
    cursor += fl.items[i].size;
  }

  uint32_t block_count = total_bytes == 0u ? 1u : (uint32_t)((total_bytes + block_size - 1u) / block_size);
  if (block_count > PUDN_PLAYER_MAX_BLOCKS) {
    free(entries);
    free(concat);
    free(fl.items);
    return PUDN_PLAYER_ERR_ARG;
  }

  uint8_t *leaf_hashes = (uint8_t *)malloc((size_t)block_count * 32u);
  char (*block_hex)[65] = (char (*)[65])malloc((size_t)block_count * 65u);
  if (leaf_hashes == NULL || block_hex == NULL) {
    free(leaf_hashes);
    free(block_hex);
    free(entries);
    free(concat);
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }

  for (uint32_t i = 0; i < block_count; ++i) {
    uint64_t off = (uint64_t)i * (uint64_t)block_size;
    size_t blen = total_bytes > off ? (size_t)(total_bytes - off) : 0u;
    if (blen > block_size) {
      blen = block_size;
    }
    if (sha256_bytes_hex(concat + off, blen, leaf_hashes + (size_t)i * 32u, block_hex[i]) != PUDN_PLAYER_OK) {
      free(leaf_hashes);
      free(block_hex);
      free(entries);
      free(concat);
      free(fl.items);
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
  }

  /* Reduce all 64-byte lowercase hex leaf digests into a canonical SHA-256 Merkle root */
  static const char HEX[17] = "0123456789abcdef";
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(block_count * 64u));
  if (sa == NULL) {
    free(leaf_hashes);
    free(block_hex);
    free(entries);
    free(concat);
    free(fl.items);
    return PUDN_PLAYER_ERR_OOM;
  }
  for (uint32_t i = 0; i < block_count; ++i) {
    memcpy(sa + (size_t)i * 64u, block_hex[i], 64u);
  }
  if (pudn_accel_merkle_root_batch((int32_t)block_count) != PUDN_RC_OK) {
    free(leaf_hashes);
    free(block_hex);
    free(entries);
    free(concat);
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
  out->block_count = block_count;
  out->file_count = fl.count;

  if (out_pudn_path != NULL) {
    FILE *dfp = fopen(out_pudn_path, "wb");
    if (dfp == NULL) {
      free(leaf_hashes);
      free(block_hex);
      free(entries);
      free(concat);
      free(fl.items);
      return PUDN_PLAYER_ERR_IO;
    }
    fprintf(
      dfp,
      "{\"formatVersion\":1,\"protocolVersion\":1,\"objectId\":\"%s\",\"merkleRoot\":\"%s\","
      "\"totalSize\":%llu,\"blockSize\":%u,\"blockCount\":%u,\"files\":[",
      out->object_id, out->merkle_root, (unsigned long long)total_bytes, block_size, block_count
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
    for (uint32_t i = 0; i < block_count; ++i) {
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

  free(leaf_hashes);
  free(block_hex);
  free(entries);
  free(concat);
  free(fl.items);
  return PUDN_PLAYER_OK;
}
