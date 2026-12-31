/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Reads requests written as JSON, and writes the answers. Shared by the lists
 * that a person steers by such requests.
 */
#ifndef PUDN_SDK_ASKED_H
#define PUDN_SDK_ASKED_H

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"

typedef struct {
  int32_t value;
  const char *name;
} label;

#define NAME_OF(labels, value) name_of((labels), sizeof(labels) / sizeof((labels)[0]), (int32_t)(value))

static inline const char *name_of(const label *labels, size_t count, int32_t value) {
  for (size_t i = 0u; i < count; ++i) {
    if (labels[i].value == value) {
      return labels[i].name;
    }
  }

  return "";
}

static inline void put_text(pudn_buf *b, const char *key, const char *value) {
  if (value != NULL && value[0] != '\0') {
    pudn_buf_printf(b, ",\"%s\":", key);
    pudn_buf_json(b, value);
  }
}

static inline void put_u64(pudn_buf *b, const char *key, uint64_t value) {
  pudn_buf_printf(b, ",\"%s\":%llu", key, (unsigned long long)value);
}

static inline void put_flag(pudn_buf *b, const char *key, int value) {
  pudn_buf_printf(b, ",\"%s\":%s", key, value ? "true" : "false");
}

static inline void put_list(pudn_buf *b, const char *key, const char list[][PUDN_NET_ENDPOINT_BYTES], uint32_t count) {
  pudn_buf_printf(b, ",\"%s\":[", key);

  for (uint32_t i = 0u; i < count; ++i) {
    pudn_buf_printf(b, "%s\"%s\"", i > 0u ? "," : "", list[i]);
  }

  pudn_buf_text(b, "]");
}

static inline int32_t take_text(pudn_buf *b, char **out) {
  if (b->failed) {
    pudn_buf_free(b);

    return PUDN_SDK_ERR_OOM;
  }

  *out = b->data;

  return PUDN_SDK_OK;
}

typedef struct {
  pudn_session *session;
  const pudn_json_doc *doc;
  const pudn_json_node *root;
} asked;

static inline const char *text_in(const asked *a, const char *key) { return pudn_json_str(a->doc, a->root, key); }

static inline int flag_in(const asked *a, const char *key) { return pudn_json_bool(a->doc, a->root, key, 0); }

static inline uint64_t number_in(const asked *a, const char *key, uint64_t fallback) {
  uint64_t value = 0u;

  return pudn_json_u64(a->doc, a->root, key, &value) == PUDN_PLAYER_OK ? value : fallback;
}

static inline const pudn_json_node *list_in(const asked *a, const char *key) {
  const pudn_json_node *list = pudn_json_get(a->doc, a->root, key);

  return list != NULL && list->kind == PUDN_JSON_ARRAY ? pudn_json_first(a->doc, list) : NULL;
}

static inline uint32_t relays_in(const asked *a, const char *key, char out[PUDN_URI_MAX_RELAYS][PUDN_NET_ENDPOINT_BYTES]) {
  uint32_t count = 0u;

  for (const pudn_json_node *n = list_in(a, key); n != NULL && count < PUDN_URI_MAX_RELAYS; n = pudn_json_next(a->doc, n)) {
    pudn_endpoint ep;

    if (n->kind == PUDN_JSON_STRING && pudn_endpoint_parse(n->text, &ep) == PUDN_PLAYER_OK) {
      pudn_endpoint_format(&ep, out[count++]);
    }
  }

  return count;
}

static inline int32_t copy_optional(char **out, const char *text) {
  *out = text != NULL && text[0] != '\0' ? sdk_strdup(text) : NULL;

  return text == NULL || text[0] == '\0' || *out != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_OOM;
}

static inline int32_t tell_ok(int32_t rc, char **out) {
  if (rc == PUDN_SDK_OK) {
    *out = sdk_strdup("{\"ok\":true}");
  }

  return rc != PUDN_SDK_OK || *out != NULL ? rc : PUDN_SDK_ERR_OOM;
}

static inline char *read_file(const char *path, size_t most, size_t *len) {
  struct stat st;
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  char *text = NULL;

  if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size <= most) {
    text = (char *)malloc((size_t)st.st_size + 1u);

    if (text != NULL && pread(fd, text, (size_t)st.st_size, 0) == st.st_size) {
      *len = (size_t)st.st_size;
      text[*len] = '\0';
    } else {
      free(text);
      text = NULL;
    }
  }

  if (fd >= 0) {
    close(fd);
  }

  return text;
}

#endif /* PUDN_SDK_ASKED_H */
