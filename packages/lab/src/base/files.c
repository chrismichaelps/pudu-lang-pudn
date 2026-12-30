/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Files and folders. Removing never follows a link out of the folder.
 */
#include "base.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define COPY_BYTES 65536u

void lab_join(char out[LAB_PATH_BYTES], const char *folder, const char *name) {
  if (!lab_format(out, LAB_PATH_BYTES, "%s/%s", folder, name)) {
    lab_die("a path is too long: %s", name);
  }
}

int lab_exists(const char *path) {
  struct stat info;

  return stat(path, &info) == 0;
}

int64_t lab_file_size(const char *path) {
  struct stat info;

  return stat(path, &info) == 0 && S_ISREG(info.st_mode) ? (int64_t)info.st_size : -1;
}

int lab_read_file(const char *path, size_t most, char **data, size_t *len) {
  int64_t size = lab_file_size(path);
  FILE *file = size >= 0 && (uint64_t)size <= most ? fopen(path, "rb") : NULL;

  if (file == NULL) {
    return -1;
  }

  *data = (char *)lab_alloc((size_t)size + 1u, 1u);
  *len = fread(*data, 1u, (size_t)size, file);
  fclose(file);

  if (*len != (size_t)size) {
    lab_free(*data);
    *data = NULL;

    return -1;
  }

  return 0;
}

int lab_write_file(const char *path, const void *data, size_t len, unsigned mode) {
  char next[LAB_PATH_BYTES];

  if (!lab_format(next, sizeof(next), "%s.new", path)) {
    return -1;
  }

  (void)unlink(next);

  int fd = open(next, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, (mode_t)mode);

  if (fd < 0) {
    return -1;
  }

  const uint8_t *at = (const uint8_t *)data;

  while (len > 0u) {
    ssize_t wrote = write(fd, at, len);

    if (wrote <= 0) {
      break;
    }

    at += wrote;
    len -= (size_t)wrote;
  }

  if (close(fd) != 0 || len > 0u || rename(next, path) != 0) {
    (void)unlink(next);

    return -1;
  }

  return 0;
}

int lab_make_folder(const char *path) {
  char part[LAB_PATH_BYTES];

  if (!lab_format(part, sizeof(part), "%s", path)) {
    return -1;
  }

  for (char *at = part + 1; ; ++at) {
    char kept = *at;

    if (kept == '/' || kept == '\0') {
      *at = '\0';

      if (mkdir(part, 0700) != 0 && errno != EEXIST) {
        return -1;
      }

      *at = kept;
    }

    if (kept == '\0') {
      struct stat info;

      return stat(path, &info) == 0 && S_ISDIR(info.st_mode) ? 0 : -1;
    }
  }
}

int lab_remove_tree(const char *path) {
  struct stat info;

  if (lstat(path, &info) != 0) {
    return errno == ENOENT ? 0 : -1;
  }

  if (!S_ISDIR(info.st_mode)) {
    return unlink(path);
  }

  (void)chmod(path, 0700);

  DIR *folder = opendir(path);

  if (folder == NULL) {
    return -1;
  }

  int rc = 0;

  for (struct dirent *entry; (entry = readdir(folder)) != NULL;) {
    char inner[LAB_PATH_BYTES];

    if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
      lab_join(inner, path, entry->d_name);
      rc |= lab_remove_tree(inner);
    }
  }

  closedir(folder);

  return rc != 0 ? -1 : rmdir(path);
}

int lab_copy_file(const char *from, const char *to) {
  static _Thread_local uint8_t part[COPY_BYTES];
  FILE *in = fopen(from, "rb");
  FILE *out = in != NULL ? fopen(to, "wb") : NULL;
  int ok = out != NULL;

  while (ok && !feof(in)) {
    size_t got = fread(part, 1u, sizeof(part), in);

    ok = !ferror(in) && fwrite(part, 1u, got, out) == got;
  }

  if (in != NULL) {
    fclose(in);
  }

  return out != NULL && fclose(out) == 0 && ok ? 0 : -1;
}

int lab_same_file(const char *one, const char *other) {
  static _Thread_local uint8_t parts[2][COPY_BYTES];
  FILE *files[2] = { fopen(one, "rb"), fopen(other, "rb") };
  int same = files[0] != NULL && files[1] != NULL;

  while (same && !feof(files[0]) && !feof(files[1])) {
    size_t got = fread(parts[0], 1u, COPY_BYTES, files[0]);

    same = !ferror(files[0]) && fread(parts[1], 1u, COPY_BYTES, files[1]) == got && !ferror(files[1]) && memcmp(parts[0], parts[1], got) == 0;
  }

  /* Files of equal length end together, or one of them has nothing left */
  same = same && (feof(files[0]) || fgetc(files[0]) == EOF) && (feof(files[1]) || fgetc(files[1]) == EOF);

  for (uint32_t i = 0u; i < 2u; ++i) {
    if (files[i] != NULL) {
      fclose(files[i]);
    }
  }

  return same;
}

int lab_real_path(const char *path, char out[LAB_PATH_BYTES]) {
  char *real = realpath(path, NULL);
  size_t len = real != NULL ? strlen(real) : LAB_PATH_BYTES;

  if (len < LAB_PATH_BYTES) {
    memcpy(out, real, len + 1u);
  }

  free(real);

  return len < LAB_PATH_BYTES ? 0 : -1;
}
