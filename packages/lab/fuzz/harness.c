/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Runs targets for the laboratory. A batch holds many inputs, each after its
 * length. One character is written per input, so the first one that is missing
 * tells which input ended the program.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include "harness.h"

#define EDGES 65536u
#define INPUT_MOST (1u << 20)
#define LINE_MOST 4096u

void fuzz_broken(const char *what) {
  fprintf(stderr, "\nbroken promise: %s\n", what);
  fflush(stderr);
  abort();
}

int fuzz_line(const uint8_t *data, size_t len, int *other) {
  int fds[2];

  /* Always fits the buffer of the line, so writing never waits */
  size_t take = len < LINE_MOST ? len : LINE_MOST;

  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return -1;
  }

  if (write(fds[1], data, take) != (ssize_t)take) {
    close(fds[0]);
    close(fds[1]);

    return -1;
  }

  (void)shutdown(fds[1], SHUT_WR);
  *other = fds[1];

  return fds[0];
}

#ifndef FUZZ_OUTSIDE /* Another engine counts, copies and runs by itself */

static uint8_t *g_seen = NULL;
static uint32_t g_guards = 0u;
static int g_new = 0;

/* The compiler calls these at every edge of an instrumented file */
void __sanitizer_cov_trace_pc_guard_init(uint32_t *start, uint32_t *stop);
void __sanitizer_cov_trace_pc_guard(uint32_t *guard);

void __sanitizer_cov_trace_pc_guard_init(uint32_t *start, uint32_t *stop) {
  for (uint32_t *g = start; g < stop && *g == 0u; ++g) {
    *g = ++g_guards;
  }
}

void __sanitizer_cov_trace_pc_guard(uint32_t *guard) {
  if (g_seen != NULL && g_seen[*guard % EDGES] == 0u) {
    g_seen[*guard % EDGES] = 1u;
    g_new = 1;
  }
}

/* A copy of exactly this size, so that one byte too far is noticed */
static void run_on_copy(const fuzz_target *t, const uint8_t *data, size_t len) {
  uint8_t *copy = (uint8_t *)malloc(len > 0u ? len : 1u);

  if (copy != NULL) {
    memcpy(copy, data, len);
    t->run(copy, len);
    free(copy);
  }
}

static uint8_t *read_all(const char *path, size_t *len) {
  FILE *fp = fopen(path, "rb");
  long size = -1;
  uint8_t *data = NULL;

  if (fp != NULL && fseek(fp, 0, SEEK_END) == 0 && (size = ftell(fp)) >= 0 && fseek(fp, 0, SEEK_SET) == 0) {
    data = (uint8_t *)malloc((size_t)size + 1u);
  }

  if (data != NULL && fread(data, 1u, (size_t)size, fp) != (size_t)size) {
    free(data);
    data = NULL;
  }

  if (fp != NULL) {
    fclose(fp);
  }

  *len = size > 0 ? (size_t)size : 0u;

  return data;
}

static int open_map(const char *path) {
  int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

  if (fd < 0 || ftruncate(fd, (off_t)EDGES) != 0) {
    return -1;
  }

  void *map = mmap(NULL, EDGES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

  close(fd);
  g_seen = map != MAP_FAILED ? (uint8_t *)map : NULL;

  return g_seen != NULL ? 0 : -1;
}

static int run_batch(const fuzz_target *t, const char *path, const char *map) {
  size_t len = 0u;
  uint8_t *all = read_all(path, &len);

  if (all == NULL || open_map(map) != 0) {
    free(all);

    return 2;
  }

  for (size_t at = 0u; at + 4u <= len;) {
    size_t size = (size_t)all[at] << 24 | (size_t)all[at + 1u] << 16 | (size_t)all[at + 2u] << 8 | all[at + 3u];

    at += 4u;

    if (size > INPUT_MOST || size > len - at) {
      return 2;
    }

    g_new = 0;
    run_on_copy(t, all + at, size);
    at += size;

    if (write(STDOUT_FILENO, g_new ? "n" : ".", 1u) != 1) {
      return 2;
    }
  }

  free(all);

  return 0;
}

int main(int argc, char **argv) {
  const fuzz_target *t = FUZZ_TARGETS;

  if (argc == 2 && strcmp(argv[1], "--list") == 0) {
    for (; t->name != NULL; ++t) {
      puts(t->name);
    }

    return 0;
  }

  while (argc > 3 && t->name != NULL && strcmp(t->name, argv[2]) != 0) {
    ++t;
  }

  if (argc < 4 || t->name == NULL) {
    fprintf(stderr, "Usage: %s --list | --one TARGET FILE | --batch TARGET FILE MAP\n", argv[0]);

    return 2;
  }

  if (argc == 5 && strcmp(argv[1], "--batch") == 0) {
    return run_batch(t, argv[3], argv[4]);
  }

  size_t len = 0u;
  uint8_t *data = read_all(argv[3], &len);

  if (data == NULL) {
    return 2;
  }

  run_on_copy(t, data, len);
  free(data);
  puts("survived");

  return 0;
}

#endif
