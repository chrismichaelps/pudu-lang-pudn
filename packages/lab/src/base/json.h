/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Strict JSON: read with limits, change, and write again in one fixed form, so
 * that equal documents have equal bytes.
 */
#ifndef LAB_JSON_H
#define LAB_JSON_H

#include "base.h"

#define LAB_JSON_DEPTH 32u
#define LAB_JSON_MEMBERS 256u
#define LAB_JSON_BYTES (16u * 1024u * 1024u)

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } json_kind;

typedef struct json {
  struct json *next;
  struct json *first;
  struct json *last;
  char *key;
  char *text;     /* A string, or a number as it was written */
  uint32_t count;
  json_kind kind;
  int yes;
} json;

/* Returns NULL and tells the reason for a text that is not strict JSON */
json *json_read(const char *text, size_t len, char why[160]);
json *json_load(const char *path, char why[160]);
void json_clean(json *value);
void json_free(json *value);

json *json_new(json_kind kind);
json *json_text(const char *text);
json *json_number(double value);
json *json_whole(uint64_t value);
json *json_yes(int yes);
json *json_clone(const json *value);
/* Both take over the value; set replaces a member of the same name */
json *json_add(json *array, json *value);
json *json_set(json *object, const char *key, json *value);
/* Members of over win; objects are joined and everything else is replaced */
void json_merge(json *base, const json *over);

const json *json_get(const json *object, const char *key);
const char *json_str(const json *object, const char *key, const char *otherwise);
double json_num(const json *object, const char *key, double otherwise);
int json_is_whole(const json *value, uint64_t *out);
void json_write(lab_text *out, const json *value, int indented);
void json_quote(lab_text *out, const char *text);

#endif
