/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What a fuzz program is made of: a list of targets, each a function that takes
 * any bytes and must neither crash, hang, nor break a promise of its own.
 */
#ifndef LAB_FUZZ_HARNESS_H
#define LAB_FUZZ_HARNESS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  const char *name;
  void (*run)(const uint8_t *data, size_t len);
} fuzz_target;

/* Ends with a target without a name */
extern const fuzz_target FUZZ_TARGETS[];

/* A promise that must hold. Breaking it counts as a crash. */
#define PROMISE(condition) do { if (!(condition)) { fuzz_broken(#condition); } } while (0)
void fuzz_broken(const char *what) __attribute__((noreturn));

/* The bytes as if somebody had sent them on a line and then hung up; close it after */
int fuzz_line(const uint8_t *data, size_t len, int *other);

#endif
