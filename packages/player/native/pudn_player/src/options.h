/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Command-line options of the native programs, described by a table.
 */
#ifndef PUDN_OPTIONS_H
#define PUDN_OPTIONS_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum { OPTION_FLAG, OPTION_TEXT, OPTION_U16, OPTION_U32 } option_kind;

typedef struct {
  const char *name;
  option_kind kind;
  size_t offset; /* Of an int, a const char pointer, a uint16_t or a uint32_t */
} option_rule;

static inline int option_store(const option_rule *rule, void *into, const char *value) {
  char *at = (char *)into + rule->offset;

  if (rule->kind == OPTION_TEXT) {
    memcpy(at, &value, sizeof(value));

    return 1;
  }

  char *end = NULL;

  errno = 0;
  unsigned long long number = strtoull(value, &end, 10);
  unsigned long long most = rule->kind == OPTION_U16 ? UINT16_MAX : UINT32_MAX;

  if (value[0] < '0' || value[0] > '9' || *end != '\0' || errno != 0 || number > most) {
    return 0;
  }

  uint16_t narrow = (uint16_t)number;
  uint32_t wide = (uint32_t)number;

  memcpy(at, rule->kind == OPTION_U16 ? (const void *)&narrow : (const void *)&wide, rule->kind == OPTION_U16 ? sizeof(narrow) : sizeof(wide));

  return 1;
}

/* Fills the struct the rules describe. Returns NULL, or the first argument that cannot be used */
static inline const char *options_read(int argc, char **argv, int first, const option_rule *rules, size_t count, void *into) {
  const option_rule *waiting = NULL;

  for (int i = first; i < argc; ++i) {
    if (waiting != NULL) {
      if (!option_store(waiting, into, argv[i])) {
        return waiting->name;
      }

      waiting = NULL;
      continue;
    }

    const option_rule *rule = NULL;

    for (size_t r = 0u; r < count && rule == NULL; ++r) {
      rule = strcmp(argv[i], rules[r].name) == 0 ? &rules[r] : NULL;
    }

    if (rule == NULL) {
      return argv[i];
    }

    if (rule->kind == OPTION_FLAG) {
      int on = 1;

      memcpy((char *)into + rule->offset, &on, sizeof(on));
    } else {
      waiting = rule;
    }
  }

  return waiting != NULL ? waiting->name : NULL;
}

#endif
