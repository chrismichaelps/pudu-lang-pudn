/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Strict, bounded JSON reader and growable text buffer. Descriptors arrive from
 * untrusted peers, so two readers must never disagree about what one says:
 * duplicate members, invalid UTF-8, embedded NUL, and trailing data are errors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_format.h"

#define JSON_MAX_NODES 1048576u
#define JSON_INITIAL_NODES 256u
#define BUF_INITIAL_BYTES 512u

struct pudn_json_doc {
  char *text;             /* Decoded in place, so strings point into it */
  pudn_json_node *nodes;  /* Index 0 is a sentinel, the root is index 1 */
  uint32_t count;
  uint32_t cap;
};

typedef struct {
  pudn_json_doc *doc;
  char *p;
  char *end;
} json_reader;

static uint32_t read_value(json_reader *r, uint32_t depth);

static void skip_space(json_reader *r) {
  while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r')) {
    ++r->p;
  }
}

static uint32_t new_node(json_reader *r, pudn_json_kind kind) {
  pudn_json_doc *doc = r->doc;

  if (doc->count >= JSON_MAX_NODES) {
    return 0u;
  }

  if (doc->count == doc->cap) {
    uint32_t cap = doc->cap * 2u;
    pudn_json_node *next = (pudn_json_node *)realloc(doc->nodes, (size_t)cap * sizeof(*next));

    if (next == NULL) {
      return 0u;
    }

    doc->nodes = next;
    doc->cap = cap;
  }

  pudn_json_node *node = &doc->nodes[doc->count];

  memset(node, 0, sizeof(*node));
  node->kind = kind;

  return doc->count++;
}

static int read_hex4(json_reader *r, uint32_t *out) {
  if (r->end - r->p < 4) {
    return 0;
  }

  uint32_t value = 0u;

  for (int i = 0; i < 4; ++i) {
    char c = *r->p++;
    uint32_t digit;

    if (c >= '0' && c <= '9') {
      digit = (uint32_t)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = (uint32_t)(c - 'a') + 10u;
    } else if (c >= 'A' && c <= 'F') {
      digit = (uint32_t)(c - 'A') + 10u;
    } else {
      return 0;
    }

    value = (value << 4) | digit;
  }

  *out = value;

  return 1;
}

static char *put_utf8(char *w, uint32_t code) {
  if (code < 0x80u) {
    *w++ = (char)code;
  } else if (code < 0x800u) {
    *w++ = (char)(0xC0u | (code >> 6));
    *w++ = (char)(0x80u | (code & 0x3Fu));
  } else if (code < 0x10000u) {
    *w++ = (char)(0xE0u | (code >> 12));
    *w++ = (char)(0x80u | ((code >> 6) & 0x3Fu));
    *w++ = (char)(0x80u | (code & 0x3Fu));
  } else {
    *w++ = (char)(0xF0u | (code >> 18));
    *w++ = (char)(0x80u | ((code >> 12) & 0x3Fu));
    *w++ = (char)(0x80u | ((code >> 6) & 0x3Fu));
    *w++ = (char)(0x80u | (code & 0x3Fu));
  }

  return w;
}

/* Length of the well-formed UTF-8 sequence at p, or 0 */
static size_t utf8_length(const uint8_t *p, size_t left) {
  uint8_t c = p[0];
  size_t need = c < 0x80u ? 1u : (c >= 0xC2u && c < 0xE0u) ? 2u : (c & 0xF0u) == 0xE0u ? 3u : (c >= 0xF0u && c < 0xF5u) ? 4u : 0u;

  if (need == 0u || need > left) {
    return 0u;
  }

  for (size_t i = 1u; i < need; ++i) {
    if ((p[i] & 0xC0u) != 0x80u) {
      return 0u;
    }
  }

  if ((c == 0xE0u && p[1] < 0xA0u) || (c == 0xEDu && p[1] > 0x9Fu) ||
      (c == 0xF0u && p[1] < 0x90u) || (c == 0xF4u && p[1] > 0x8Fu)) {
    return 0u;
  }

  return need;
}

int32_t pudn_text_is_utf8(const char *text) {
  size_t left = strlen(text);

  while (left > 0u) {
    size_t n = utf8_length((const uint8_t *)text, left);

    if (n == 0u) {
      return 0;
    }

    text += n;
    left -= n;
  }

  return 1;
}

static int read_escape(json_reader *r, char **w) {
  static const char FROM[] = "\"\\/bfnrt";
  static const char TO[] = "\"\\/\b\f\n\r\t";

  if (r->p >= r->end) {
    return 0;
  }

  char c = *r->p++;

  if (c != 'u') {
    const char *hit = c != '\0' ? strchr(FROM, c) : NULL;

    if (hit == NULL) {
      return 0;
    }

    *(*w)++ = TO[hit - FROM];

    return 1;
  }

  uint32_t code = 0u;

  if (!read_hex4(r, &code) || code == 0u || (code >= 0xDC00u && code <= 0xDFFFu)) {
    return 0;
  }

  if (code >= 0xD800u && code <= 0xDBFFu) {
    uint32_t low = 0u;

    if (r->end - r->p < 6 || r->p[0] != '\\' || r->p[1] != 'u') {
      return 0;
    }

    r->p += 2;

    if (!read_hex4(r, &low) || low < 0xDC00u || low > 0xDFFFu) {
      return 0;
    }

    code = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
  }

  *w = put_utf8(*w, code);

  return 1;
}

/* Decoding never grows a string, so it is rewritten over its own source text */
static int read_string(json_reader *r, const char **out, size_t *out_len) {
  if (r->p >= r->end || *r->p != '"') {
    return 0;
  }

  char *start = ++r->p;
  char *w = start;

  while (r->p < r->end) {
    uint8_t c = (uint8_t)*r->p;

    if (c == '"') {
      ++r->p;
      *w = '\0';
      *out = start;
      *out_len = (size_t)(w - start);

      return 1;
    }

    if (c == '\\') {
      ++r->p;

      if (!read_escape(r, &w)) {
        return 0;
      }

      continue;
    }

    size_t n = c < 0x20u ? 0u : utf8_length((const uint8_t *)r->p, (size_t)(r->end - r->p));

    if (n == 0u) {
      return 0;
    }

    memmove(w, r->p, n);
    w += n;
    r->p += n;
  }

  return 0;
}

static int member_exists(const pudn_json_doc *doc, uint32_t first, const char *key) {
  for (uint32_t i = first; i != 0u; i = doc->nodes[i].next) {
    if (strcmp(doc->nodes[i].key, key) == 0) {
      return 1;
    }
  }

  return 0;
}

static uint32_t read_container(json_reader *r, uint32_t depth, int is_object) {
  char close = is_object ? '}' : ']';
  uint32_t self = new_node(r, is_object ? PUDN_JSON_OBJECT : PUDN_JSON_ARRAY);

  if (self == 0u || depth >= PUDN_JSON_MAX_DEPTH) {
    return 0u;
  }

  ++r->p;
  skip_space(r);

  if (r->p < r->end && *r->p == close) {
    ++r->p;

    return self;
  }

  uint32_t last = 0u;

  for (;;) {
    const char *key = NULL;
    size_t key_len = 0u;

    skip_space(r);

    if (is_object) {
      if (r->doc->nodes[self].count >= PUDN_JSON_MAX_MEMBERS || !read_string(r, &key, &key_len) ||
          member_exists(r->doc, r->doc->nodes[self].first, key)) {
        return 0u;
      }

      skip_space(r);

      if (r->p >= r->end || *r->p++ != ':') {
        return 0u;
      }
    }

    uint32_t child = read_value(r, depth + 1u);

    if (child == 0u) {
      return 0u;
    }

    r->doc->nodes[child].key = key;

    if (last == 0u) {
      r->doc->nodes[self].first = child;
    } else {
      r->doc->nodes[last].next = child;
    }

    last = child;
    r->doc->nodes[self].count++;
    skip_space(r);

    if (r->p >= r->end) {
      return 0u;
    }

    char c = *r->p++;

    if (c == close) {
      return self;
    }

    if (c != ',') {
      return 0u;
    }
  }
}

static uint32_t read_literal(json_reader *r, const char *word, pudn_json_kind kind, int32_t boolean) {
  size_t len = strlen(word);

  if ((size_t)(r->end - r->p) < len || memcmp(r->p, word, len) != 0) {
    return 0u;
  }

  r->p += len;

  uint32_t self = new_node(r, kind);

  if (self != 0u) {
    r->doc->nodes[self].boolean = boolean;
  }

  return self;
}

static size_t digits(json_reader *r) {
  char *start = r->p;

  while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
    ++r->p;
  }

  return (size_t)(r->p - start);
}

static uint32_t read_number(json_reader *r) {
  char *start = r->p;

  if (*r->p == '-') {
    ++r->p;
  }

  char *integer = r->p;
  size_t n = digits(r);

  if (n == 0u || (n > 1u && *integer == '0')) {
    return 0u;
  }

  if (r->p < r->end && *r->p == '.') {
    ++r->p;

    if (digits(r) == 0u) {
      return 0u;
    }
  }

  if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
    ++r->p;

    if (r->p < r->end && (*r->p == '+' || *r->p == '-')) {
      ++r->p;
    }

    if (digits(r) == 0u) {
      return 0u;
    }
  }

  uint32_t self = new_node(r, PUDN_JSON_NUMBER);

  if (self != 0u) {
    r->doc->nodes[self].text = start;
    r->doc->nodes[self].len = (size_t)(r->p - start);
  }

  return self;
}

static uint32_t read_value(json_reader *r, uint32_t depth) {
  skip_space(r);

  if (r->p >= r->end) {
    return 0u;
  }

  switch (*r->p) {
    case '{': return read_container(r, depth, 1);

    case '[': return read_container(r, depth, 0);

    case 't': return read_literal(r, "true", PUDN_JSON_BOOL, 1);

    case 'f': return read_literal(r, "false", PUDN_JSON_BOOL, 0);

    case 'n': return read_literal(r, "null", PUDN_JSON_NULL, 0);

    case '"': {
      const char *text = NULL;
      size_t len = 0u;

      if (!read_string(r, &text, &len)) {
        return 0u;
      }

      uint32_t self = new_node(r, PUDN_JSON_STRING);

      if (self != 0u) {
        r->doc->nodes[self].text = text;
        r->doc->nodes[self].len = len;
      }

      return self;
    }

    default: return read_number(r);
  }
}

/*
 * NAME
 *      pudn_json_parse - read one complete JSON document
 *
 * SYNOPSIS
 *      pudn_json_doc *pudn_json_parse(const char *text, size_t len);
 *
 * DESCRIPTION
 *      Copies text and decodes it into a flat node table. Depth, node count,
 *      and members per object are bounded.
 *
 * RETURN VALUE
 *      Returns a document to release with pudn_json_free(), or NULL.
 */
pudn_json_doc *pudn_json_parse(const char *text, size_t len) {
  if (text == NULL || len == 0u || len > PUDN_MAX_DESC_BYTES) {
    return NULL;
  }

  pudn_json_doc *doc = (pudn_json_doc *)calloc(1u, sizeof(*doc));

  if (doc == NULL) {
    return NULL;
  }

  doc->text = (char *)malloc(len + 1u);
  doc->nodes = (pudn_json_node *)calloc(JSON_INITIAL_NODES, sizeof(*doc->nodes));
  doc->cap = JSON_INITIAL_NODES;
  doc->count = 1u;

  if (doc->text == NULL || doc->nodes == NULL) {
    pudn_json_free(doc);

    return NULL;
  }

  memcpy(doc->text, text, len);
  doc->text[len] = '\0';

  json_reader r = { doc, doc->text, doc->text + len };
  uint32_t root = read_value(&r, 0u);

  skip_space(&r);

  if (root == 0u || r.p != r.end) {
    pudn_json_free(doc);

    return NULL;
  }

  return doc;
}

void pudn_json_free(pudn_json_doc *doc) {
  if (doc != NULL) {
    free(doc->nodes);
    free(doc->text);
    free(doc);
  }
}

const pudn_json_node *pudn_json_root(const pudn_json_doc *doc) {
  return doc != NULL ? &doc->nodes[1] : NULL;
}

const pudn_json_node *pudn_json_first(const pudn_json_doc *doc, const pudn_json_node *parent) {
  return (doc != NULL && parent != NULL && parent->first != 0u) ? &doc->nodes[parent->first] : NULL;
}

const pudn_json_node *pudn_json_next(const pudn_json_doc *doc, const pudn_json_node *node) {
  return (doc != NULL && node != NULL && node->next != 0u) ? &doc->nodes[node->next] : NULL;
}

const pudn_json_node *pudn_json_get(const pudn_json_doc *doc, const pudn_json_node *object, const char *key) {
  if (object == NULL || object->kind != PUDN_JSON_OBJECT) {
    return NULL;
  }

  for (const pudn_json_node *n = pudn_json_first(doc, object); n != NULL; n = pudn_json_next(doc, n)) {
    if (strcmp(n->key, key) == 0) {
      return n;
    }
  }

  return NULL;
}

const char *pudn_json_str(const pudn_json_doc *doc, const pudn_json_node *object, const char *key) {
  const pudn_json_node *n = pudn_json_get(doc, object, key);

  return (n != NULL && n->kind == PUDN_JSON_STRING) ? n->text : NULL;
}

int32_t pudn_json_u64(const pudn_json_doc *doc, const pudn_json_node *object, const char *key, uint64_t *out) {
  const pudn_json_node *n = pudn_json_get(doc, object, key);

  if (n == NULL || n->kind != PUDN_JSON_NUMBER || n->len == 0u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  uint64_t value = 0u;

  for (size_t i = 0u; i < n->len; ++i) {
    char c = n->text[i];

    if (c < '0' || c > '9') {
      return PUDN_PLAYER_ERR_ARG;
    }

    uint64_t digit = (uint64_t)(c - '0');

    if (value > (UINT64_MAX - digit) / 10u) {
      return PUDN_PLAYER_ERR_ARG;
    }

    value = value * 10u + digit;
  }

  *out = value;

  return PUDN_PLAYER_OK;
}

int32_t pudn_json_bool(const pudn_json_doc *doc, const pudn_json_node *object, const char *key, int32_t fallback) {
  const pudn_json_node *n = pudn_json_get(doc, object, key);

  return (n != NULL && n->kind == PUDN_JSON_BOOL) ? n->boolean : fallback;
}

static int buf_reserve(pudn_buf *buf, size_t extra) {
  if (buf->failed) {
    return 0;
  }

  if (buf->len + extra + 1u <= buf->cap) {
    return 1;
  }

  size_t cap = buf->cap == 0u ? BUF_INITIAL_BYTES : buf->cap;

  while (cap < buf->len + extra + 1u) {
    cap *= 2u;
  }

  char *next = (char *)realloc(buf->data, cap);

  if (next == NULL) {
    buf->failed = 1;

    return 0;
  }

  buf->data = next;
  buf->cap = cap;

  return 1;
}

void pudn_buf_put(pudn_buf *buf, const char *text, size_t len) {
  if (buf_reserve(buf, len)) {
    if (len > 0u) {
      memcpy(buf->data + buf->len, text, len);
    }

    buf->len += len;
    buf->data[buf->len] = '\0';
  }
}

void pudn_buf_text(pudn_buf *buf, const char *text) {
  pudn_buf_put(buf, text, strlen(text));
}

void pudn_buf_printf(pudn_buf *buf, const char *format, ...) {
  va_list args;

  va_start(args, format);

  int need = vsnprintf(NULL, 0u, format, args);

  va_end(args);

  if (need < 0 || !buf_reserve(buf, (size_t)need)) {
    buf->failed = 1;

    return;
  }

  va_start(args, format);
  (void)vsnprintf(buf->data + buf->len, (size_t)need + 1u, format, args);
  va_end(args);
  buf->len += (size_t)need;
}

/*
 * NAME
 *      pudn_buf_json - append text as a quoted JSON string
 *
 * SYNOPSIS
 *      void pudn_buf_json(pudn_buf *buf, const char *text);
 *
 * DESCRIPTION
 *      Escapes quotes, backslashes, and control characters, and replaces each
 *      byte that is not well-formed UTF-8 with U+FFFD, so the output is always
 *      valid JSON whatever a filesystem returned.
 */
void pudn_buf_json(pudn_buf *buf, const char *text) {
  const uint8_t *p = (const uint8_t *)(text != NULL ? text : "");
  size_t left = strlen((const char *)p);

  pudn_buf_put(buf, "\"", 1u);

  while (left > 0u) {
    size_t n = utf8_length(p, left);

    if (*p == '"' || *p == '\\') {
      char pair[2] = { '\\', (char)*p };

      pudn_buf_put(buf, pair, 2u);
    } else if (*p < 0x20u) {
      pudn_buf_printf(buf, "\\u%04x", (unsigned)*p);
    } else if (n == 0u) {
      pudn_buf_put(buf, "\xEF\xBF\xBD", 3u);
      n = 1u;
    } else {
      pudn_buf_put(buf, (const char *)p, n);
    }

    p += n;
    left -= n;
  }

  pudn_buf_put(buf, "\"", 1u);
}

void pudn_buf_free(pudn_buf *buf) {
  free(buf->data);
  memset(buf, 0, sizeof(*buf));
}
