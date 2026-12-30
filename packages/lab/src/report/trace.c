/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The trace of an experiment. Its digest covers every event, so two runs can be
 * compared even when only the first events were written down.
 */
#include "report.h"

#include <pthread.h>
#include <string.h>

#include "digest.h"

typedef void (*trace_listener)(lab_trace *trace, const lab_event *event);

struct lab_trace {
  pthread_mutex_t lock;
  FILE *file;
  uint64_t most_lines;
  uint64_t count;
  char scenario[LAB_NAME_BYTES];
  sha256 digest;
  trace_listener listeners[2];
};

static void digest_event(lab_trace *t, const lab_event *e) {
  uint64_t numbers[4] = { e->at, (uint64_t)e->who << 32 | e->other, e->value, e->severity };
  uint8_t bytes[32];

  for (uint32_t i = 0u; i < 32u; ++i) {
    bytes[i] = (uint8_t)(numbers[i / 8u] >> (8u * (i % 8u)));
  }

  sha256_add(&t->digest, bytes, sizeof(bytes));
  sha256_add(&t->digest, e->kind, strlen(e->kind) + 1u);
}

static void write_event(lab_trace *t, const lab_event *e) {
  static const char *const SEVERITIES[] = { "ordinary", "notable", "violation" };

  if (t->file != NULL && (e->number < t->most_lines || e->severity > 1u)) {
    fprintf(t->file, "%llu,%s,%llu,", (unsigned long long)e->number, t->scenario, (unsigned long long)e->at);

    if (e->who != TRACE_NOBODY) {
      fprintf(t->file, "%u", e->who);
    }

    fputc(',', t->file);

    if (e->other != TRACE_NOBODY) {
      fprintf(t->file, "%u", e->other);
    }

    fprintf(t->file, ",%s,%llu,%s\n", e->kind, (unsigned long long)e->value, SEVERITIES[e->severity]);
  }
}

lab_trace *trace_new(const char *path, uint64_t most_lines, const char *scenario_id) {
  lab_trace *t = (lab_trace *)lab_alloc(1u, sizeof(*t));

  (void)pthread_mutex_init(&t->lock, NULL);
  sha256_begin(&t->digest);
  (void)lab_format(t->scenario, sizeof(t->scenario), "%s", scenario_id);
  t->most_lines = most_lines;
  t->listeners[0] = digest_event;
  t->listeners[1] = write_event;
  t->file = path != NULL ? fopen(path, "w") : NULL;

  if (t->file != NULL) {
    fputs("event,scenario,time_us,participant,other,category,value,severity\n", t->file);
  }

  return t;
}

void trace_event(lab_trace *t, uint64_t at, const char *kind, uint32_t who, uint32_t other, uint64_t value, uint8_t severity) {
  if (t != NULL) {
    (void)pthread_mutex_lock(&t->lock);

    lab_event event = { t->count++, at, who, other, kind, value, severity };

    for (uint32_t i = 0u; i < LAB_COUNT(t->listeners); ++i) {
      t->listeners[i](t, &event);
    }

    (void)pthread_mutex_unlock(&t->lock);
  }
}

uint64_t trace_count(const lab_trace *t) { return t->count; }

void trace_end(lab_trace *t, char digest[65]) {
  uint8_t bytes[32];

  if (t->file != NULL) {
    fclose(t->file);
  }

  sha256_end(&t->digest, bytes);
  lab_hex(bytes, sizeof(bytes), digest);
  (void)pthread_mutex_destroy(&t->lock);
  lab_free(t);
}
