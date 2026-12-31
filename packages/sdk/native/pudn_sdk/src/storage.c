/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Maps object blocks onto the files they live in. Shared content is read in
 * place and downloads are written straight into their final layout, so an
 * object never takes more than its own size on disk.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "engine.h"

#define STORAGE_NAME_ATTEMPTS 1000
#define STORAGE_COPY_BYTES (1024u * 1024u)
#define PACE_ARREARS_US 250000u     /* Late wakes are made up for as far back as this, and no pause is */

uint64_t sdk_now_ms(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/*
 * NAME
 *      sdk_pace_book - the next moment this many bytes fit in a rate
 *
 * DESCRIPTION
 *      Times are in microseconds, and each booking moves free_at on. A system
 *      wakes a sleeper late, on a busy machine by a tenth of a second. The next
 *      bookings make up for that, since otherwise each one would add its own
 *      delay and the speed would stay far below the rate.
 */
uint64_t sdk_pace_book(uint64_t *free_at, uint64_t rate, uint64_t now, size_t bytes) {
  if (rate == 0u) {
    return now;
  }

  uint64_t earliest = now > PACE_ARREARS_US ? now - PACE_ARREARS_US : 0u;
  uint64_t at = *free_at > earliest ? *free_at : earliest;

  *free_at = at + (uint64_t)bytes * 1000000u / rate;

  return at;
}

/* Nothing is left of what was booked, so forgetting it gives nobody more than keeping it */
int sdk_pace_is_settled(uint64_t free_at, uint64_t now) {
  return free_at + PACE_ARREARS_US <= now;
}

int32_t sdk_random(uint8_t *out, size_t len) {
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  int ok = fd >= 0 && read(fd, out, len) == (ssize_t)len;

  if (fd >= 0) {
    close(fd);
  }

  return ok ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
}

/* A number from 0 up to, but not including, the one given */
uint32_t sdk_by_chance(uint32_t below) {
  uint32_t chance = 0u;

  (void)sdk_random((uint8_t *)&chance, sizeof(chance));

  return chance % below;
}

int32_t sdk_random_hex(char *out, size_t digits) {
  static const char HEX[] = "0123456789abcdef";
  uint8_t raw[32];
  size_t bytes = digits / 2u;

  if (bytes > sizeof(raw) || sdk_random(raw, bytes) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_IO;
  }

  for (size_t i = 0u; i < bytes; ++i) {
    out[2u * i] = HEX[raw[i] >> 4];
    out[2u * i + 1u] = HEX[raw[i] & 15u];
  }

  out[2u * bytes] = '\0';

  return PUDN_SDK_OK;
}

char *sdk_strdup(const char *text) {
  size_t len = strlen(text) + 1u;
  char *copy = (char *)malloc(len);

  if (copy != NULL) {
    memcpy(copy, text, len);
  }

  return copy;
}

char *sdk_join(const char *a, const char *b) {
  size_t cap = strlen(a) + strlen(b) + 2u;
  char *path = (char *)malloc(cap);

  if (path != NULL) {
    snprintf(path, cap, "%s/%s", a, b);
  }

  return path;
}

/* A lone file is stored under its own name, anything else as a folder */
int sdk_is_single_file(const pudn_descriptor *desc) {
  return desc->file_count == 1u && strchr(desc->files[0].rel_path, '/') == NULL;
}

/* Create a folder and its missing parents */
int32_t sdk_make_folder(const char *path) {
  char *copy = sdk_strdup(path);

  if (copy == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  int32_t rc = PUDN_SDK_OK;

  for (char *p = copy + 1; rc == PUDN_SDK_OK; ++p) {
    if (*p != '/' && *p != '\0') {
      continue;
    }

    char saved = *p;

    *p = '\0';

    struct stat st;

    if (mkdir(copy, 0755) != 0 && (errno != EEXIST || stat(copy, &st) != 0 || !S_ISDIR(st.st_mode))) {
      rc = PUDN_SDK_ERR_IO;
    }

    *p = saved;

    if (saved == '\0') {
      break;
    }
  }

  free(copy);

  return rc;
}

/* Path of one bundled file; root itself when it is a regular file */
static char *file_path(const char *root, const pudn_bundle_file *file, int is_folder) {
  return is_folder ? sdk_join(root, file->rel_path) : sdk_strdup(root);
}

static int root_is_folder(const char *root) {
  struct stat st;

  return stat(root, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Read or write the bytes of one block, which may span many files */
static int32_t block_io(const pudn_descriptor *desc, const char *root, uint32_t block, uint8_t *out, const uint8_t *in) {
  uint64_t at = desc->offsets[block];
  uint64_t end = desc->offsets[block + 1u];
  uint64_t start = at;
  int is_folder = root_is_folder(root);

  for (uint32_t i = 0u; i < desc->file_count && at < end; ++i) {
    const pudn_bundle_file *f = &desc->files[i];

    if (at < f->offset || at >= f->offset + f->length) {
      continue;
    }

    uint64_t stop = f->offset + f->length < end ? f->offset + f->length : end;
    char *path = file_path(root, f, is_folder);
    int fd = path != NULL ? open(path, (in != NULL ? O_WRONLY : O_RDONLY) | O_NOFOLLOW | O_CLOEXEC) : -1;

    free(path);

    if (fd < 0) {
      return PUDN_SDK_ERR_IO;
    }

    while (at < stop) {
      size_t want = (size_t)(stop - at);
      off_t where = (off_t)(at - f->offset);
      ssize_t n = in != NULL ? pwrite(fd, in + (at - start), want, where) : pread(fd, out + (at - start), want, where);

      if (n < 0 && errno == EINTR) {
        continue;
      }

      if (n <= 0) {
        break;
      }

      at += (uint64_t)n;
    }

    if (close(fd) != 0 || at < stop) {
      return PUDN_SDK_ERR_IO;
    }
  }

  return at == end ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
}

/* What the file holds with the edits over it, which must be what was published */
int32_t sdk_storage_read(const pudn_descriptor *desc, const char *root, const sdk_edits *edits, uint32_t block, uint8_t *out) {
  char actual[65];
  size_t len = (size_t)(desc->offsets[block + 1u] - desc->offsets[block]);
  int32_t rc = block_io(desc, root, block, out, NULL);

  if (rc == PUDN_SDK_OK) {
    sdk_edits_apply(edits, desc->offsets[block], out, len);
  }

  if (rc == PUDN_SDK_OK && (pudn_secure_sha256_hex(out, len, actual) != PUDN_PLAYER_OK ||
                            memcmp(actual, desc->digests[block], 64u) != 0)) {
    rc = PUDN_SDK_ERR_INTEGRITY;
  }

  return rc;
}

int32_t sdk_storage_write(const pudn_descriptor *desc, const char *root, uint32_t block, const uint8_t *data) {
  return block_io(desc, root, block, NULL, data);
}

typedef int32_t (*file_step)(const char *path, const pudn_bundle_file *file);

static int32_t for_each_file(const pudn_descriptor *desc, const char *root, int is_folder, file_step step) {
  int32_t rc = PUDN_SDK_OK;

  for (uint32_t i = 0u; rc == PUDN_SDK_OK && i < desc->file_count; ++i) {
    char *path = file_path(root, &desc->files[i], is_folder);

    rc = path != NULL ? step(path, &desc->files[i]) : PUDN_SDK_ERR_OOM;
    free(path);
  }

  return rc;
}

static int32_t create_sparse(const char *path, const pudn_bundle_file *file) {
  char *folder = sdk_strdup(path);
  char *slash = folder != NULL ? strrchr(folder, '/') : NULL;

  if (slash == NULL) {
    free(folder);

    return PUDN_SDK_ERR_IO;
  }

  *slash = '\0';

  int32_t rc = sdk_make_folder(folder);

  free(folder);

  int fd = rc == PUDN_SDK_OK ? open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644) : -1;

  if (fd < 0) {
    return PUDN_SDK_ERR_IO;
  }

  rc = ftruncate(fd, (off_t)file->length) == 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;

  return close(fd) == 0 ? rc : PUDN_SDK_ERR_IO;
}

static int32_t check_length(const char *path, const pudn_bundle_file *file) {
  struct stat st;

  return stat(path, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == file->length ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
}

static int32_t sync_file(const char *path, const pudn_bundle_file *file) {
  (void)file;

  int fd = open(path, O_RDONLY | O_CLOEXEC);

  if (fd < 0) {
    return PUDN_SDK_ERR_IO;
  }

  int32_t rc = fsync(fd) == 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;

  close(fd);

  return rc;
}

/* Lay out every file at full length without writing its bytes */
int32_t sdk_storage_prepare(const pudn_descriptor *desc, const char *root) {
  return for_each_file(desc, root, !sdk_is_single_file(desc), create_sparse);
}

int32_t sdk_storage_check(const pudn_descriptor *desc, const char *root) {
  return for_each_file(desc, root, root_is_folder(root), check_length);
}

int32_t sdk_storage_sync(const pudn_descriptor *desc, const char *root) {
  return for_each_file(desc, root, root_is_folder(root), sync_file);
}

/*
 * Delete only the files this object describes, then folders left empty by it,
 * so anything the user added to the folder survives.
 */
int32_t sdk_storage_delete(const pudn_descriptor *desc, const char *root) {
  if (!root_is_folder(root)) {
    return unlink(root) == 0 || errno == ENOENT ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
  }

  int32_t rc = PUDN_SDK_OK;
  size_t root_len = strlen(root);

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    char *path = sdk_join(root, desc->files[i].rel_path);

    if (path == NULL) {
      return PUDN_SDK_ERR_OOM;
    }

    if (unlink(path) != 0 && errno != ENOENT) {
      rc = PUDN_SDK_ERR_IO;
    }

    for (char *slash = strrchr(path, '/'); slash != NULL && (size_t)(slash - path) > root_len; slash = strrchr(path, '/')) {
      *slash = '\0';

      if (rmdir(path) != 0) {
        break;
      }
    }

    free(path);
  }

  (void)rmdir(root);

  return rc;
}

/* The new file is there already, at its full length */
static int32_t copy_file(const char *from, const char *to, uint8_t *chunk, int32_t (*stops)(void *user), void *user) {
  int in = open(from, O_RDONLY | O_CLOEXEC);
  int out = open(to, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
  int32_t rc = in >= 0 && out >= 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
  ssize_t n = 1;

  while (rc == PUDN_SDK_OK && n > 0) {
    n = read(in, chunk, STORAGE_COPY_BYTES);

    if (n < 0 && errno == EINTR) {
      n = 1;
      continue;
    }

    rc = n < 0 ? PUDN_SDK_ERR_IO : stops(user) ? PUDN_SDK_ERR_CANCELLED : PUDN_SDK_OK;

    for (ssize_t at = 0; rc == PUDN_SDK_OK && at < n;) {
      ssize_t put = write(out, chunk + at, (size_t)(n - at));

      if (put < 0 && errno == EINTR) {
        continue;
      }

      rc = put > 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
      at += put;
    }
  }

  if (in >= 0) {
    close(in);
  }

  if (out >= 0 && close(out) != 0) {
    rc = rc == PUDN_SDK_OK ? PUDN_SDK_ERR_IO : rc;
  }

  return rc;
}

int32_t sdk_storage_copy(const pudn_descriptor *desc, const char *from, const char *to, int32_t (*stops)(void *user), void *user) {
  int is_folder = root_is_folder(from);
  uint8_t *chunk = (uint8_t *)malloc(STORAGE_COPY_BYTES);
  int32_t rc = chunk != NULL ? for_each_file(desc, to, is_folder, create_sparse) : PUDN_SDK_ERR_OOM;

  for (uint32_t i = 0u; rc == PUDN_SDK_OK && i < desc->file_count; ++i) {
    char *source = file_path(from, &desc->files[i], is_folder);
    char *target = file_path(to, &desc->files[i], is_folder);

    rc = source != NULL && target != NULL ? copy_file(source, target, chunk, stops, user) : PUDN_SDK_ERR_OOM;
    free(source);
    free(target);
  }

  free(chunk);
  rc = rc == PUDN_SDK_OK ? sdk_storage_sync(desc, to) : rc;

  if (rc != PUDN_SDK_OK) {
    (void)sdk_storage_delete(desc, to);
  }

  return rc;
}

/*
 * NAME
 *      sdk_storage_reserve - choose where a download goes
 *
 * DESCRIPTION
 *      Picks the first of "name", "name (2)", and so on for which neither the
 *      finished path nor its .pudnpart sibling exists. Nothing already on disk
 *      is ever overwritten.
 */
int32_t sdk_storage_reserve(const pudn_descriptor *desc, const char *folder, const char *name, char **path, char **part) {
  char leaf[300];
  int32_t rc = sdk_make_folder(folder);
  const char *safe = sdk_is_single_file(desc) ? desc->files[0].rel_path : name;
  const char *dot = sdk_is_single_file(desc) ? strrchr(safe, '.') : NULL;
  int stem = dot != NULL && dot != safe ? (int)(dot - safe) : (int)strlen(safe);
  const char *lead = safe[0] == '.' ? "_" : ""; /* Never create a hidden name */

  for (int n = 1; rc == PUDN_SDK_OK && n <= STORAGE_NAME_ATTEMPTS; ++n) {
    if (n == 1) {
      snprintf(leaf, sizeof(leaf), "%s%s", lead, safe);
    } else {
      snprintf(leaf, sizeof(leaf), "%s%.*s (%d)%s", lead, stem, safe, n, safe + stem);
    }

    struct stat st;
    char *full = sdk_join(folder, leaf);
    size_t cap = full != NULL ? strlen(full) + sizeof(".pudnpart") : 0u;
    char *temp = full != NULL ? (char *)malloc(cap) : NULL;

    if (temp == NULL) {
      free(full);

      return PUDN_SDK_ERR_OOM;
    }

    snprintf(temp, cap, "%s.pudnpart", full);

    if (lstat(full, &st) != 0 && errno == ENOENT && lstat(temp, &st) != 0 && errno == ENOENT) {
      *path = full;
      *part = temp;

      return PUDN_SDK_OK;
    }

    free(full);
    free(temp);
  }

  return PUDN_SDK_ERR_IO;
}
