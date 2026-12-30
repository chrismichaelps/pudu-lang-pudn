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

int usage_of(pid_t pid, process_usage *out);
/* When it began, in units of the system; 0 when there is no such program */
uint64_t usage_started(pid_t pid);

#endif
