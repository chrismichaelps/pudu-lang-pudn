/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What a program uses, asked of the system.
 */
#ifndef LAB_USAGE_H
#define LAB_USAGE_H

#include <sys/types.h>

#include "platform.h"

/* Of one program, with the processor time of the children it has waited for */
int usage_of(pid_t pid, process_usage *out);
/* When it began, in units of the system; 0 when there is no such program */
uint64_t usage_started(pid_t pid);

/* A program, by its number and the time it began */
typedef struct {
  pid_t pid;
  uint64_t started;
} relative;

/* Forgets those of the list that ended, adds the group of the leader and the children of all, and returns how many there are now */
uint32_t usage_relatives(pid_t leader, relative *list, uint32_t count, uint32_t cap);
/* Adds copies of a program that work in a folder and began at this time or later, whoever started them */
uint32_t usage_settlers(const char *folder, const char *program, uint64_t since, relative *list, uint32_t count, uint32_t cap);

#endif
