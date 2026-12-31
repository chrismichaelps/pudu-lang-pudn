/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_format.h"

#define PUB_PROBE_BYTES 4096u
#define PUB_MAX_DEPTH 64u
#define PUB_TMP_SUFFIX_BYTES 32u

#if defined(__APPLE__)
#define PUB_CHANGED_AT(st) ((st).st_mtimespec)
#else
#define PUB_CHANGED_AT(st) ((st).st_mtim)
#endif

typedef struct {
  const char *root;       /* Path of the published file or folder */
  int is_folder;
  pudn_bundle_file *files;
  uint32_t count;
  uint32_t cap;
} scan_list;

typedef struct {
  pudn_descriptor *desc;
  const pudn_publish_options *options;
  uint8_t *block;
  size_t fill;
  uint32_t index;
  uint64_t done;
} hash_run;

static int cmp_files(const void *a, const void *b) {
  return strcmp(((const pudn_bundle_file *)a)->rel_path, ((const pudn_bundle_file *)b)->rel_path);
}

static char *join_path(const char *dir, const char *rel) {
  size_t cap = strlen(dir) + strlen(rel) + 2u;
  char *full = (char *)malloc(cap);

  if (full != NULL) {
    snprintf(full, cap, "%s%s%s", dir, rel[0] != '\0' ? "/" : "", rel);
  }

  return full;
}

static int32_t scan_push(scan_list *list, const char *rel, uint64_t size) {
  if (list->count >= PUDN_PLAYER_MAX_BUNDLE_FILES || !pudn_path_is_portable(rel)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (list->count == list->cap) {
    uint32_t cap = list->cap == 0u ? 16u : list->cap * 2u;
    pudn_bundle_file *next = (pudn_bundle_file *)realloc(list->files, (size_t)cap * sizeof(*next));

    if (next == NULL) {
      return PUDN_PLAYER_ERR_OOM;
    }

    list->files = next;
    list->cap = cap;
  }

  pudn_bundle_file *f = &list->files[list->count++];

  memset(f, 0, sizeof(*f));
  snprintf(f->rel_path, sizeof(f->rel_path), "%s", rel);
  f->length = size;

  return PUDN_PLAYER_OK;
}

static int32_t scan_folder(scan_list *list, const char *rel, uint32_t depth) {
  if (depth >= PUB_MAX_DEPTH) {
    return PUDN_PLAYER_ERR_ARG;
  }

  char *path = join_path(list->root, rel);
  DIR *dir = path != NULL ? opendir(path) : NULL;

  free(path);

  if (dir == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  int32_t rc = PUDN_PLAYER_OK;
  struct dirent *ent;

  while (rc == PUDN_PLAYER_OK && (ent = readdir(dir)) != NULL) {
    if (ent->d_name[0] == '.') {
      continue; /* Hidden files and the two dot entries are never published */
    }

    char *child = rel[0] == '\0' ? join_path(ent->d_name, "") : join_path(rel, ent->d_name);
    char *full = child != NULL ? join_path(list->root, child) : NULL;
    struct stat st;

    if (full == NULL) {
      rc = PUDN_PLAYER_ERR_OOM;
    } else if (lstat(full, &st) != 0) {
      rc = PUDN_PLAYER_ERR_IO;
    } else if (S_ISDIR(st.st_mode)) {
      rc = scan_folder(list, child, depth + 1u);
    } else if (S_ISREG(st.st_mode)) {
      /* lstat keeps links, pipes, and devices from ever being followed (CWE-59) */
      rc = scan_push(list, child, (uint64_t)st.st_size);
    }

    free(full);
    free(child);
  }

  closedir(dir);

  return rc;
}

static int32_t flush_block(hash_run *run) {
  if (run->index >= run->desc->block_count ||
      pudn_secure_sha256_hex(run->block, run->fill, run->desc->digests[run->index]) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  run->desc->offsets[run->index++] = run->done;
  run->done += run->fill;
  run->fill = 0u;

  if (run->options->progress != NULL &&
      run->options->progress(run->options->progress_user, run->done, run->desc->total_bytes) != 0) {
    return PUDN_PLAYER_ERR_CANCELLED;
  }

  return PUDN_PLAYER_OK;
}

/* Whether nobody wrote to the file since */
static int is_untouched(FILE *fp, const struct stat *before) {
  struct stat now;

  return fstat(fileno(fp), &now) == 0 && now.st_size == before->st_size &&
         PUB_CHANGED_AT(now).tv_sec == PUB_CHANGED_AT(*before).tv_sec && PUB_CHANGED_AT(now).tv_nsec == PUB_CHANGED_AT(*before).tv_nsec;
}

static int32_t hash_file(hash_run *run, const char *path, pudn_bundle_file *file) {
  FILE *fp = fopen(path, "rb");

  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  const pudn_publish_filter *filter = run->options->filter;
  struct stat before;
  int32_t rc = fstat(fileno(fp), &before) == 0 ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;

  if (rc == PUDN_PLAYER_OK && filter != NULL) {
    rc = filter->look(filter->user, fileno(fp), file);
  }

  uint8_t probe[PUB_PROBE_BYTES];
  pudn_media_info info;
  size_t got = fread(probe, 1u, sizeof(probe), fp);

  (void)pudn_media_probe_buf(probe, got, file->rel_path, &info);
  file->kind = info.kind;
  file->browser_playable = info.browser_playable;
  snprintf(file->mime_type, sizeof(file->mime_type), "%s", info.mime_type);
  snprintf(file->container, sizeof(file->container), "%s", info.container);
  rewind(fp);

  uint64_t left = file->length;

  while (rc == PUDN_PLAYER_OK && left > 0u) {
    size_t want = run->desc->block_size - run->fill;

    if ((uint64_t)want > left) {
      want = (size_t)left;
    }

    if (fread(run->block + run->fill, 1u, want, fp) != want) {
      rc = PUDN_PLAYER_ERR_IO; /* Truncated while it was being hashed */
      break;
    }

    if (filter != NULL) {
      filter->change(filter->user, file->offset + (file->length - left), run->block + run->fill, want);
    }

    run->fill += want;
    left -= want;

    if (run->fill == run->desc->block_size) {
      rc = flush_block(run);
    }
  }

  if (rc == PUDN_PLAYER_OK && (fgetc(fp) != EOF || !is_untouched(fp, &before))) {
    rc = PUDN_PLAYER_ERR_IO; /* Changed while it was being hashed */
  }

  fclose(fp);

  return rc;
}

static int32_t hash_all(const scan_list *list, pudn_descriptor *desc, const pudn_publish_options *options) {
  if (desc->block_size == 0u || desc->block_size > PUDN_PLAYER_MAX_BLOCK_BYTES) {
    return PUDN_PLAYER_ERR_ARG;
  }

  hash_run run = { desc, options, (uint8_t *)malloc(desc->block_size), 0u, 0u, 0u };
  int32_t rc = run.block != NULL ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_OOM;
  uint64_t cursor = 0u;

  for (uint32_t i = 0u; rc == PUDN_PLAYER_OK && i < desc->file_count; ++i) {
    pudn_bundle_file *f = &desc->files[i];
    char *path = list->is_folder ? join_path(list->root, f->rel_path) : join_path(list->root, "");

    f->index = i;
    f->offset = cursor;
    cursor += f->length;
    rc = path != NULL ? hash_file(&run, path, f) : PUDN_PLAYER_ERR_OOM;
    free(path);
  }

  if (rc == PUDN_PLAYER_OK && (run.fill > 0u || run.index == 0u)) {
    rc = flush_block(&run);
  }

  free(run.block);
  desc->offsets[desc->block_count] = desc->total_bytes;

  return rc;
}

static int32_t seal_root(pudn_descriptor *desc) {
  char *leaves = (char *)malloc((size_t)desc->block_count * 64u);

  if (leaves == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  for (uint32_t i = 0u; i < desc->block_count; ++i) {
    memcpy(leaves + (size_t)i * 64u, desc->digests[i], 64u);
  }

  int32_t rc = pudn_secure_merkle_root_hex(leaves, desc->block_count, desc->merkle_root);

  free(leaves);
  snprintf(desc->object_id, sizeof(desc->object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, desc->merkle_root);

  return rc;
}

static int32_t scan_input(const char *input_path, scan_list *list, char name[256]) {
  struct stat st;
  char *real = NULL;

  if (lstat(input_path, &st) != 0 || (real = realpath(input_path, NULL)) == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  const char *slash = strrchr(real, '/');
  const char *base = slash != NULL ? slash + 1 : real;
  int32_t rc = PUDN_PLAYER_ERR_ARG;

  if (pudn_path_is_portable(base)) {
    snprintf(name, 256u, "%s", base);

    if (S_ISDIR(st.st_mode)) {
      list->is_folder = 1;
      rc = scan_folder(list, "", 0u);
    } else if (S_ISREG(st.st_mode)) {
      rc = scan_push(list, name, (uint64_t)st.st_size);
    }
  }

  free(real);

  if (rc == PUDN_PLAYER_OK && list->count == 0u) {
    rc = PUDN_PLAYER_ERR_IO;
  }

  if (rc == PUDN_PLAYER_OK) {
    qsort(list->files, list->count, sizeof(*list->files), cmp_files);
  }

  return rc;
}

/*
 * NAME
 *      pudn_publish_build - hash a file or folder into a descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_publish_build(const char *input_path,
 *                                 const pudn_publish_options *options,
 *                                 pudn_descriptor **out);
 *
 * DESCRIPTION
 *      Scans input_path recursively, classifies every file, and hashes the
 *      content through one block-sized buffer, so memory does not depend on
 *      object size. A file that changes size while being read is an error.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK and a descriptor to release with
 *      pudn_descriptor_free(), PUDN_PLAYER_ERR_CANCELLED when the progress
 *      callback asked to stop, or an error code.
 */
int32_t pudn_publish_build(const char *input_path, const pudn_publish_options *options, pudn_descriptor **out) {
  static const pudn_publish_options DEFAULTS = { 0u, NULL, NULL, NULL, NULL, NULL };

  if (input_path == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *out = NULL;
  options = options != NULL ? options : &DEFAULTS;

  if (options->block_size > PUDN_PLAYER_MAX_BLOCK_BYTES) {
    return PUDN_PLAYER_ERR_ARG;
  }

  scan_list list = { input_path, 0, NULL, 0u, 0u };
  pudn_descriptor *desc = (pudn_descriptor *)calloc(1u, sizeof(*desc));
  int32_t rc = desc != NULL ? scan_input(input_path, &list, desc->name) : PUDN_PLAYER_ERR_OOM;

  if (rc == PUDN_PLAYER_OK && options->name != NULL) {
    if (pudn_path_is_portable(options->name) && strchr(options->name, '/') == NULL) {
      snprintf(desc->name, sizeof(desc->name), "%s", options->name);
    } else {
      rc = PUDN_PLAYER_ERR_ARG;
    }
  }

  if (rc != PUDN_PLAYER_OK) {
    free(list.files);
    pudn_descriptor_free(desc);

    return rc;
  }

  desc->files = list.files;
  desc->file_count = list.count;

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    desc->total_bytes += desc->files[i].length;
  }

  desc->block_size = options->block_size != 0u ? options->block_size : pudn_auto_block_size(desc->total_bytes);

  uint64_t blocks = desc->total_bytes / desc->block_size + (desc->total_bytes % desc->block_size != 0u ? 1u : 0u);

  if (blocks > PUDN_PLAYER_MAX_BLOCKS) {
    pudn_descriptor_free(desc);

    return PUDN_PLAYER_ERR_ARG;
  }

  desc->block_count = blocks > 0u ? (uint32_t)blocks : 1u;
  desc->max_block_bytes = desc->total_bytes < desc->block_size ? (uint32_t)desc->total_bytes : desc->block_size;
  desc->digests = (char (*)[65])calloc(desc->block_count, 65u);
  desc->offsets = (uint64_t *)calloc((size_t)desc->block_count + 1u, sizeof(uint64_t));
  rc = desc->digests != NULL && desc->offsets != NULL ? hash_all(&list, desc, options) : PUDN_PLAYER_ERR_OOM;

  if (rc == PUDN_PLAYER_OK) {
    rc = seal_root(desc);
  }

  if (rc == PUDN_PLAYER_OK && options->signing_seed != NULL) {
    rc = pudn_descriptor_sign(desc, options->signing_seed);
  }

  if (rc != PUDN_PLAYER_OK) {
    pudn_descriptor_free(desc);

    return rc;
  }

  *out = desc;

  return PUDN_PLAYER_OK;
}

/* Fill the link that commits to desc and to its exact encoded bytes */
int32_t pudn_publish_link(const pudn_descriptor *desc, const char *json, size_t len, pudn_parsed_uri *out) {
  if (desc == NULL || json == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(out, 0, sizeof(*out));
  memcpy(out->object_id, desc->object_id, sizeof(out->object_id));
  memcpy(out->root_hex, desc->merkle_root, sizeof(out->root_hex));
  memcpy(out->name, desc->name, sizeof(out->name));

  return pudn_secure_sha256_hex((const uint8_t *)json, len, out->meta_hex);
}

/*
 * NAME
 *      pudn_write_file_atomic - replace a file in one step
 *
 * SYNOPSIS
 *      int32_t pudn_write_file_atomic(const char *path, const void *data,
 *                                     size_t len, uint32_t mode);
 *
 * DESCRIPTION
 *      Writes and syncs a sibling temporary file, then renames it over path, so
 *      readers and crashes see either the old content or the new.
 */
int32_t pudn_write_file_atomic(const char *path, const void *data, size_t len, uint32_t mode) {
  size_t cap = strlen(path) + PUB_TMP_SUFFIX_BYTES;
  char *tmp = (char *)malloc(cap);

  if (tmp == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  snprintf(tmp, cap, "%s.tmpXXXXXX", path);

  int fd = mkstemp(tmp);

  if (fd < 0) {
    free(tmp);

    return PUDN_PLAYER_ERR_IO;
  }

  const uint8_t *p = (const uint8_t *)data;
  size_t left = len;

  while (left > 0u) {
    ssize_t n = write(fd, p, left);

    if (n <= 0) {
      break;
    }

    p += n;
    left -= (size_t)n;
  }

  /* It is private so far. Where the system refuses to open it to others it stays so, and nothing is lost. */
  if (mode != 0600u) {
    (void)fchmod(fd, (mode_t)mode);
  }

  int ok = left == 0u && fsync(fd) == 0;

  ok = close(fd) == 0 && ok;
  ok = ok && rename(tmp, path) == 0;

  if (!ok) {
    (void)unlink(tmp);
  }

  free(tmp);

  return ok ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
}

/*
 * NAME
 *      pudn_publish_path - publish a file or folder and write its descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_publish_path(const char *input_path,
 *                                const char *out_pudn_path,
 *                                uint32_t block_size,
 *                                pudn_publish_result *out);
 *
 * DESCRIPTION
 *      Runs pudn_publish_build() and writes the descriptor to out_pudn_path
 *      unless that is NULL. A block_size of 0 selects one automatically.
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
  if (out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(out, 0, sizeof(*out));

  pudn_publish_options options = { block_size, NULL, NULL, NULL, NULL, NULL };
  pudn_descriptor *desc = NULL;
  int32_t rc = pudn_publish_build(input_path, &options, &desc);

  if (rc != PUDN_PLAYER_OK) {
    return rc;
  }

  pudn_buf json = { NULL, 0u, 0u, 0 };
  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_parsed_uri uri;

  rc = pudn_descriptor_encode(desc, &json);

  if (rc == PUDN_PLAYER_OK) {
    rc = pudn_publish_link(desc, json.data, json.len, &uri);
  }

  if (rc == PUDN_PLAYER_OK) {
    rc = pudn_link_format(&uri, &link);
  }

  if (rc == PUDN_PLAYER_OK && out_pudn_path != NULL) {
    rc = pudn_write_file_atomic(out_pudn_path, json.data, json.len, 0644u);
  }

  if (rc == PUDN_PLAYER_OK) {
    memcpy(out->object_id, desc->object_id, sizeof(out->object_id));
    memcpy(out->merkle_root, desc->merkle_root, sizeof(out->merkle_root));
    memcpy(out->meta_hex, uri.meta_hex, sizeof(out->meta_hex));
    snprintf(out->share_link, sizeof(out->share_link), "%s", link.data);
    out->total_bytes = desc->total_bytes;
    out->block_count = desc->block_count;
    out->file_count = desc->file_count;
  }

  pudn_buf_free(&json);
  pudn_buf_free(&link);
  pudn_descriptor_free(desc);

  return rc;
}
