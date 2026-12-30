/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The same targets for a search engine that brings its own way to run and to
 * change inputs. It calls the function below by its usual name; FUZZ_TARGET
 * says which target it means.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t len);

static const fuzz_target *chosen(void) {
  const char *name = getenv("FUZZ_TARGET");

  for (const fuzz_target *t = FUZZ_TARGETS; name != NULL && t->name != NULL; ++t) {
    if (strcmp(t->name, name) == 0) {
      return t;
    }
  }

  fputs("FUZZ_TARGET has to be one of", stderr);

  for (const fuzz_target *t = FUZZ_TARGETS; t->name != NULL; ++t) {
    fprintf(stderr, " %s", t->name);
  }

  fputc('\n', stderr);
  exit(2);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t len) {
  static const fuzz_target *target;

  if (target == NULL) {
    target = chosen();
  }

  target->run(data, len);

  return 0;
}
