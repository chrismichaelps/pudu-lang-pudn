/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

#define ANSWER_MOST 500u            /* Objects told at once, so that no answer is long */

typedef struct {
  uint64_t at;
  sdk_object *object;
} change;

int32_t sdk_changes_open(sdk_changes *c) {
  (void)pthread_mutex_init(&c->lock, NULL);
  c->at = 0u;
  c->forgot = 0u;
  c->gone_count = 0u;

  return sdk_random_hex(c->epoch, 16u);
}

void sdk_changes_close(sdk_changes *c) { pthread_mutex_destroy(&c->lock); }

void sdk_changes_remove(sdk_changes *c, const char *id) {
  pthread_mutex_lock(&c->lock);

  sdk_gone *g = &c->gone[c->gone_count++ % SDK_CHANGES_GONE];

  c->forgot = c->gone_count > SDK_CHANGES_GONE ? g->at : c->forgot;
  snprintf(g->id, sizeof(g->id), "%s", id);
  g->at = ++c->at;
  pthread_mutex_unlock(&c->lock);
}

/* A number that differs when what is told about an object does */
static uint64_t print_of(sdk_object *o) {
  pudn_object_info info;
  uint64_t print = 14695981039346656037ull;

  sdk_object_info(o, &info);

  for (size_t i = 0u; i < sizeof(info); i += sizeof(uint64_t)) {
    uint64_t part = 0u;
    size_t len = sizeof(info) - i < sizeof(part) ? sizeof(info) - i : sizeof(part);

    memcpy(&part, (const uint8_t *)&info + i, len);
    print = (print ^ part) * 1099511628211ull;
    print ^= print >> 32;
  }

  return print | 1u;                /* 0 is an object nobody looked at yet */
}

static int cmp_change(const void *a, const void *b) {
  uint64_t x = ((const change *)a)->at;
  uint64_t y = ((const change *)b)->at;

  return (x > y) - (x < y);
}

/* The objects with a number after since, the oldest difference first */
static uint32_t look(sdk_changes *c, sdk_object **list, uint32_t count, uint64_t since, change *out) {
  uint32_t found = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    uint64_t print = print_of(list[i]);

    if (print != list[i]->told_print) {
      list[i]->told_print = print;
      list[i]->changed_at = ++c->at;
    }

    if (list[i]->changed_at > since) {
      out[found++] = (change) { list[i]->changed_at, list[i] };
    }
  }

  qsort(out, found, sizeof(*out), cmp_change);

  return found;
}

static void put_gone(pudn_buf *buf, const sdk_changes *c, uint64_t since, uint64_t to) {
  uint64_t first = c->gone_count > SDK_CHANGES_GONE ? c->gone_count - SDK_CHANGES_GONE : 0u;
  int some = 0;

  for (uint64_t i = first; i < c->gone_count; ++i) {
    const sdk_gone *g = &c->gone[i % SDK_CHANGES_GONE];

    if (g->at > since && g->at <= to) {
      pudn_buf_printf(buf, "%s\"%s\"", some ? "," : "", g->id);
      some = 1;
    }
  }
}

/*
 * NAME
 *      pudn_session_changes_json - tell which objects are different
 *
 * DESCRIPTION
 *      Begins with 0 and an empty epoch, then takes the at and epoch of the last
 *      answer. When fresh is true the answer begins anew and what was known is
 *      to be forgotten. When more is true another part is ready at once.
 */
int32_t pudn_session_changes_json(pudn_session *s, uint64_t since, const char *epoch, char **out) {
  sdk_changes *c = &s->changes;
  pudn_buf buf = { NULL, 0u, 0u, 0 };
  uint32_t count = 0u;

  *out = NULL;
  pthread_mutex_lock(&c->lock);

  sdk_object **list = sdk_object_snapshot(s, &count);
  change *found = (change *)malloc(((size_t)count + 1u) * sizeof(*found));

  if (list == NULL || found == NULL) {
    pthread_mutex_unlock(&c->lock);
    sdk_object_snapshot_free(list, list != NULL ? count : 0u);
    free(found);

    return PUDN_SDK_ERR_OOM;
  }

  int fresh = since == 0u || epoch == NULL || strcmp(epoch, c->epoch) != 0 || since > c->at || since < c->forgot;
  uint64_t from = fresh ? 0u : since;
  uint32_t total = look(c, list, count, from, found);
  int more = total > ANSWER_MOST;
  uint32_t told = more ? ANSWER_MOST : total;
  uint64_t to = more ? found[told - 1u].at : c->at;

  pudn_buf_printf(&buf, "{\"epoch\":\"%s\",\"at\":%llu,\"fresh\":%s,\"more\":%s,\"removed\":[", c->epoch, (unsigned long long)to,
                  fresh ? "true" : "false", more ? "true" : "false");
  put_gone(&buf, c, from, to);
  pthread_mutex_unlock(&c->lock);
  pudn_buf_text(&buf, "],\"objects\":[");

  for (uint32_t i = 0u; i < told; ++i) {
    pudn_buf_text(&buf, i > 0u ? "," : "");
    sdk_object_put(&buf, found[i].object);
  }

  pudn_buf_text(&buf, "]}");
  free(found);
  sdk_object_snapshot_free(list, count);

  if (buf.failed) {
    pudn_buf_free(&buf);

    return PUDN_SDK_ERR_OOM;
  }

  *out = buf.data;

  return PUDN_SDK_OK;
}
