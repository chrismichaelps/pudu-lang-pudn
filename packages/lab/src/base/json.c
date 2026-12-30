/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * JSON reader and writer.
 */
#include "json.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const char *at;
  const char *end;
  const char *begin;
  char *why;
  uint32_t depth;
} reader;

json *json_new(json_kind kind) {
  json *value = (json *)lab_alloc(1u, sizeof(json));

  value->kind = kind;

  return value;
}

void json_free(json *value) {
  while (value != NULL) {
    json *next = value->next;

    json_free(value->first);
    lab_free(value->key);
    lab_free(value->text);
    lab_free(value);
    value = next;
  }
}

json *json_text(const char *text) {
  json *value = json_new(JSON_STRING);

  value->text = lab_copy(text);

  return value;
}

json *json_whole(uint64_t number) {
  char text[24];
  json *value = json_new(JSON_NUMBER);

  (void)lab_format(text, sizeof(text), "%llu", (unsigned long long)number);
  value->text = lab_copy(text);

  return value;
}

json *json_number(double number) {
  char text[40];

  if (!isfinite(number)) {
    return json_new(JSON_NULL);
  }

  if (number >= 0.0 && number < 9e15 && number == floor(number)) {
    return json_whole((uint64_t)number);
  }

  json *value = json_new(JSON_NUMBER);

  (void)lab_format(text, sizeof(text), "%.6g", number);
  value->text = lab_copy(text);

  return value;
}

json *json_yes(int yes) {
  json *value = json_new(JSON_BOOL);

  value->yes = yes != 0;

  return value;
}

json *json_add(json *array, json *value) {
  if (array->last != NULL) {
    array->last->next = value;
  } else {
    array->first = value;
  }

  array->last = value;
  array->count++;

  return value;
}

static json *member(const json *object, const char *key) {
  for (json *m = object != NULL && object->kind == JSON_OBJECT ? object->first : NULL; m != NULL; m = m->next) {
    if (strcmp(m->key, key) == 0) {
      return m;
    }
  }

  return NULL;
}

json *json_set(json *object, const char *key, json *value) {
  json *old = member(object, key);

  if (old == NULL) {
    value->key = lab_copy(key);

    return json_add(object, value);
  }

  json_free(old->first);
  lab_free(old->text);
  old->first = value->first;
  old->last = value->last;
  old->text = value->text;
  old->count = value->count;
  old->kind = value->kind;
  old->yes = value->yes;
  lab_free(value);

  return old;
}

json *json_clone(const json *value) {
  json *copy = json_new(value->kind);

  copy->yes = value->yes;
  copy->text = value->text != NULL ? lab_copy(value->text) : NULL;

  for (const json *m = value->first; m != NULL; m = m->next) {
    json *inner = json_clone(m);

    inner->key = m->key != NULL ? lab_copy(m->key) : NULL;
    json_add(copy, inner);
  }

  return copy;
}

void json_merge(json *base, const json *over) {
  for (const json *m = over->first; m != NULL; m = m->next) {
    json *mine = member(base, m->key);

    if (mine != NULL && mine->kind == JSON_OBJECT && m->kind == JSON_OBJECT) {
      json_merge(mine, m);
    } else {
      json_set(base, m->key, json_clone(m));
    }
  }
}

const json *json_get(const json *object, const char *key) { return member(object, key); }

const char *json_str(const json *object, const char *key, const char *otherwise) {
  const json *m = member(object, key);

  return m != NULL && m->kind == JSON_STRING ? m->text : otherwise;
}

double json_num(const json *object, const char *key, double otherwise) {
  const json *m = member(object, key);

  return m != NULL && m->kind == JSON_NUMBER ? strtod(m->text, NULL) : otherwise;
}

int json_is_whole(const json *value, uint64_t *out) {
  if (value->kind != JSON_NUMBER || strspn(value->text, "0123456789") != strlen(value->text)) {
    return 0;
  }

  errno = 0;
  *out = strtoull(value->text, NULL, 10);

  return errno == 0;
}

static void *refuse(reader *r, const char *what) {
  if (r->why[0] == '\0') {
    (void)lab_format(r->why, 160u, "%s at byte %zu", what, (size_t)(r->at - r->begin));
  }

  return NULL;
}

static void skip(reader *r) {
  while (r->at < r->end && (*r->at == ' ' || *r->at == '\t' || *r->at == '\n' || *r->at == '\r')) {
    ++r->at;
  }
}

static int read_code(reader *r, uint32_t *out) {
  *out = 0u;

  for (uint32_t i = 0u; i < 4u; ++i, ++r->at) {
    char c = r->at < r->end ? *r->at : 'x';
    uint32_t digit = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10)
                   : c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10) : 16u;

    if (digit > 15u) {
      return 0;
    }

    *out = *out << 4 | digit;
  }

  return 1;
}

static void put_code(lab_text *out, uint32_t c) {
  char b[4];
  size_t n = c < 0x80u ? 1u : c < 0x800u ? 2u : c < 0x10000u ? 3u : 4u;
  static const uint8_t HEAD[] = { 0u, 0u, 0xc0u, 0xe0u, 0xf0u };

  for (size_t i = n - 1u; i > 0u; --i, c >>= 6) {
    b[i] = (char)(0x80u | (c & 0x3fu));
  }

  b[0] = (char)(HEAD[n] | c);
  lab_put(out, b, n);
}

/* The length of the UTF-8 character here, or 0 when it is none */
static size_t utf8_len(const uint8_t *at, size_t left) {
  size_t n = at[0] < 0x80u ? 1u : at[0] >= 0xc2u && at[0] < 0xe0u ? 2u : (at[0] & 0xf0u) == 0xe0u ? 3u : at[0] >= 0xf0u && at[0] < 0xf5u ? 4u : 0u;

  if (n == 0u || n > left) {
    return 0u;
  }

  for (size_t i = 1u; i < n; ++i) {
    if ((at[i] & 0xc0u) != 0x80u) {
      return 0u;
    }
  }

  if ((at[0] == 0xe0u && at[1] < 0xa0u) || (at[0] == 0xedu && at[1] > 0x9fu) || (at[0] == 0xf0u && at[1] < 0x90u) || (at[0] == 0xf4u && at[1] > 0x8fu)) {
    return 0u;
  }

  return n;
}

static int read_escape(reader *r, lab_text *out) {
  static const char FROM[] = "\"\\/bfnrt";
  static const char TO[] = "\"\\/\b\f\n\r\t";
  uint32_t code;
  uint32_t low;
  char c = r->at < r->end ? *r->at++ : '\0';
  const char *known = c != '\0' ? strchr(FROM, c) : NULL;

  if (known != NULL) {
    lab_put(out, TO + (known - FROM), 1u);

    return 1;
  }

  if (c != 'u' || !read_code(r, &code) || code == 0u || (code >= 0xdc00u && code < 0xe000u)) {
    return 0;
  }

  if (code >= 0xd800u && code < 0xdc00u) {
    if (r->end - r->at < 6 || r->at[0] != '\\' || r->at[1] != 'u') {
      return 0;
    }

    r->at += 2;

    if (!read_code(r, &low) || low < 0xdc00u || low >= 0xe000u) {
      return 0;
    }

    code = 0x10000u + ((code - 0xd800u) << 10) + (low - 0xdc00u);
  }

  put_code(out, code);

  return 1;
}

static char *read_string(reader *r) {
  lab_text out = { NULL, 0u, 0u };

  lab_put(&out, "", 0u);
  ++r->at;

  while (r->at < r->end && *r->at != '"') {
    size_t n = utf8_len((const uint8_t *)r->at, (size_t)(r->end - r->at));

    if (*r->at == '\\') {
      ++r->at;

      if (!read_escape(r, &out)) {
        break;
      }
    } else if (n == 0u || (uint8_t)*r->at < 0x20u) {
      break;
    } else {
      lab_put(&out, r->at, n);
      r->at += n;
    }
  }

  if (r->at >= r->end || *r->at != '"') {
    lab_text_free(&out);

    return (char *)refuse(r, "a broken string");
  }

  ++r->at;

  return out.data;
}

static json *read_number(reader *r) {
  const char *from = r->at;
  const char *p = r->at;
#define DIGITS_HERE(p) (*(p) >= '0' && *(p) <= '9')
  p += *p == '-';

  int ok = DIGITS_HERE(p);

  if (*p == '0') {
    ++p;
  } else {
    while (DIGITS_HERE(p)) {
      ++p;
    }
  }

  if (ok && *p == '.') {
    ok = DIGITS_HERE(p + 1);

    for (++p; DIGITS_HERE(p); ++p) {
    }
  }

  if (ok && (*p == 'e' || *p == 'E')) {
    p += p[1] == '+' || p[1] == '-' ? 2 : 1;
    ok = DIGITS_HERE(p);

    while (DIGITS_HERE(p)) {
      ++p;
    }
  }
#undef DIGITS_HERE
  if (!ok || p - from > 40) {
    return (json *)refuse(r, "a broken number");
  }

  json *value = json_new(JSON_NUMBER);
  lab_text text = { NULL, 0u, 0u };

  lab_put(&text, from, (size_t)(p - from));
  value->text = text.data;
  r->at = p;

  return value;
}

static json *read_value(reader *r);

static json *read_group(reader *r, json_kind kind) {
  char close = kind == JSON_OBJECT ? '}' : ']';
  json *group = json_new(kind);

  ++r->at;
  skip(r);

  if (r->at < r->end && *r->at == close) {
    ++r->at;

    return group;
  }

  for (;;) {
    char *key = NULL;

    skip(r);

    if (kind == JSON_OBJECT) {
      key = r->at < r->end && *r->at == '"' ? read_string(r) : (char *)refuse(r, "a member without a name");
      skip(r);

      if (key == NULL || group->count >= LAB_JSON_MEMBERS || member(group, key) != NULL || r->at >= r->end || *r->at != ':') {
        (void)refuse(r, key != NULL && member(group, key) != NULL ? "a member given twice" : "a broken member");
        lab_free(key);
        break;
      }

      ++r->at;
    }

    json *value = read_value(r);

    if (value == NULL) {
      lab_free(key);
      break;
    }

    value->key = key;
    json_add(group, value);
    skip(r);

    if (r->at < r->end && *r->at == ',') {
      ++r->at;
      continue;
    }

    if (r->at < r->end && *r->at == close) {
      ++r->at;

      return group;
    }

    (void)refuse(r, "a list that does not end");
    break;
  }

  json_free(group);

  return NULL;
}

static json *read_value(reader *r) {
  static const struct { const char *word; json_kind kind; int yes; } WORDS[] = { { "true", JSON_BOOL, 1 }, { "false", JSON_BOOL, 0 }, { "null", JSON_NULL, 0 } };
  json *value = NULL;

  skip(r);

  if (r->at >= r->end || ++r->depth > LAB_JSON_DEPTH) {
    return (json *)refuse(r, r->at >= r->end ? "an early end" : "too many levels");
  }

  if (*r->at == '{' || *r->at == '[') {
    value = read_group(r, *r->at == '{' ? JSON_OBJECT : JSON_ARRAY);
  } else if (*r->at == '"') {
    char *text = read_string(r);

    if (text != NULL) {
      value = json_new(JSON_STRING);
      value->text = text;
    }
  } else if (*r->at == '-' || (*r->at >= '0' && *r->at <= '9')) {
    value = read_number(r);
  } else {
    for (uint32_t i = 0u; i < 3u && value == NULL; ++i) {
      size_t len = strlen(WORDS[i].word);

      if ((size_t)(r->end - r->at) >= len && memcmp(r->at, WORDS[i].word, len) == 0) {
        value = json_new(WORDS[i].kind);
        value->yes = WORDS[i].yes;
        r->at += len;
      }
    }

    if (value == NULL) {
      (void)refuse(r, "an unknown word");
    }
  }

  --r->depth;

  return value;
}

json *json_read(const char *text, size_t len, char why[160]) {
  /* A copy with a NUL behind it, so that looking one character ahead is safe */
  char *copy = (char *)lab_alloc(len + 1u, 1u);

  if (len > 0u) {
    memcpy(copy, text, len);
  }

  reader r = { copy, copy + len, copy, why, 0u };

  why[0] = '\0';

  json *value = len > LAB_JSON_BYTES ? (json *)refuse(&r, "too long a text") : read_value(&r);

  skip(&r);

  if (value != NULL && r.at != r.end) {
    (void)refuse(&r, "text after the end");
    json_free(value);
    value = NULL;
  }

  lab_free(copy);

  return value;
}

/* For a document from elsewhere that is going to be shown */
void json_clean(json *v) {
  for (json *at = v; at != NULL; at = at->next) {
    if (at->text != NULL) {
      lab_clean(at->text);
    }

    if (at->key != NULL) {
      lab_clean(at->key);
    }

    json_clean(at->first);
  }
}

json *json_load(const char *path, char why[160]) {
  char *text = NULL;
  size_t len = 0u;

  if (lab_read_file(path, LAB_JSON_BYTES, &text, &len) != 0) {
    (void)lab_format(why, 160u, "cannot be read");

    return NULL;
  }

  json *value = json_read(text, len, why);

  lab_free(text);

  return value;
}

void json_quote(lab_text *out, const char *text) {
  lab_puts(out, "\"");

  for (const uint8_t *c = (const uint8_t *)text; *c != 0u; ++c) {
    if (*c == '"' || *c == '\\') {
      lab_printf(out, "\\%c", *c);
    } else if (*c < 0x20u) {
      lab_printf(out, "\\u%04x", *c);
    } else {
      lab_put(out, c, 1u);
    }
  }

  lab_puts(out, "\"");
}

static void write_at(lab_text *out, const json *value, int indented, int level) {
  int is_object = value->kind == JSON_OBJECT;

  switch (value->kind) {
    case JSON_NULL: lab_puts(out, "null"); return;

    case JSON_BOOL: lab_puts(out, value->yes ? "true" : "false"); return;

    case JSON_NUMBER: lab_puts(out, value->text); return;

    case JSON_STRING: json_quote(out, value->text); return;

    case JSON_ARRAY: case JSON_OBJECT: break;
  }

  lab_puts(out, is_object ? "{" : "[");

  for (const json *m = value->first; m != NULL; m = m->next) {
    if (indented) {
      lab_printf(out, "\n%*s", 2 * (level + 1), "");
    }

    if (is_object) {
      json_quote(out, m->key);
      lab_puts(out, indented ? ": " : ":");
    }

    write_at(out, m, indented, level + 1);
    lab_puts(out, m->next != NULL ? "," : "");
  }

  if (indented && value->first != NULL) {
    lab_printf(out, "\n%*s", 2 * level, "");
  }

  lab_puts(out, is_object ? "}" : "]");
}

void json_write(lab_text *out, const json *value, int indented) { write_at(out, value, indented, 0); }
