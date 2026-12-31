/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Canonical PUDN v1 object format: strict bounded JSON reader, growable text
 * buffer, and the one descriptor codec shared by the publisher, the stream
 * engine, the node, and the session engine.
 */
#ifndef PUDN_FORMAT_H
#define PUDN_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include "pudn_player.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_FORMAT_VERSION 1u
#define PUDN_OBJECT_ID_PREFIX "pudn:obj:v1:sha256-v1:"
#define PUDN_LINK_PREFIX "pudn://v1/"
#define PUDN_SIGNATURE_DOMAIN "PUDN-SIG-V1"
#define PUDN_JSON_MAX_DEPTH 32u
#define PUDN_JSON_MAX_MEMBERS 64u
#define PUDN_AUTO_BLOCK_TARGET 8192u /* Blocks per object before the size doubles */

typedef enum {
  PUDN_JSON_NULL = 0,
  PUDN_JSON_BOOL = 1,
  PUDN_JSON_NUMBER = 2,
  PUDN_JSON_STRING = 3,
  PUDN_JSON_ARRAY = 4,
  PUDN_JSON_OBJECT = 5
} pudn_json_kind;

typedef struct {
  pudn_json_kind kind;
  uint32_t next;        /* Index of the next sibling, 0 when last */
  uint32_t first;       /* Index of the first child, 0 when empty */
  uint32_t count;       /* Number of children */
  const char *key;      /* Member name inside an object, else NULL */
  const char *text;     /* Decoded string or raw number text */
  size_t len;
  int32_t boolean;
} pudn_json_node;

typedef struct pudn_json_doc pudn_json_doc;

typedef struct {
  char *data;
  size_t len;
  size_t cap;
  int32_t failed; /* Sticky allocation failure flag */
} pudn_buf;

typedef struct {
  char name[256];
  char object_id[160];
  char merkle_root[65];
  char publisher_key[65];
  char signature[129];
  int32_t is_signed;    /* 1 only when the signature was present and verified */
  uint64_t total_bytes;
  uint32_t block_size;  /* Uniform block size, 0 when blocks vary in length */
  uint32_t max_block_bytes;
  uint32_t block_count;
  uint32_t file_count;
  pudn_bundle_file *files;
  uint64_t *offsets;    /* block_count + 1 cumulative offsets */
  char (*digests)[65];
} pudn_descriptor;

/* Strict JSON reader: rejects duplicate members, bad UTF-8, NUL, and trailing data */
pudn_json_doc *pudn_json_parse(const char *text, size_t len);
void pudn_json_free(pudn_json_doc *doc);
const pudn_json_node *pudn_json_root(const pudn_json_doc *doc);
const pudn_json_node *pudn_json_get(const pudn_json_doc *doc, const pudn_json_node *object, const char *key);
const pudn_json_node *pudn_json_first(const pudn_json_doc *doc, const pudn_json_node *parent);
const pudn_json_node *pudn_json_next(const pudn_json_doc *doc, const pudn_json_node *node);
const char *pudn_json_str(const pudn_json_doc *doc, const pudn_json_node *object, const char *key);
int32_t pudn_json_u64(const pudn_json_doc *doc, const pudn_json_node *object, const char *key, uint64_t *out);
int32_t pudn_json_bool(const pudn_json_doc *doc, const pudn_json_node *object, const char *key, int32_t fallback);

/* Growable text buffer with JSON-safe string output */
void pudn_buf_put(pudn_buf *buf, const char *text, size_t len);
void pudn_buf_text(pudn_buf *buf, const char *text);
void pudn_buf_printf(pudn_buf *buf, const char *format, ...) __attribute__((format(printf, 2, 3)));
void pudn_buf_json(pudn_buf *buf, const char *text);
void pudn_buf_free(pudn_buf *buf);

/* Descriptor codec */
int32_t pudn_descriptor_parse(const char *json, size_t len, pudn_descriptor **out);
int32_t pudn_descriptor_load(const char *path, char **out_json, size_t *out_len, pudn_descriptor **out);
int32_t pudn_descriptor_encode(const pudn_descriptor *desc, pudn_buf *out);
int32_t pudn_descriptor_sign(pudn_descriptor *desc, const uint8_t seed[32]);
uint32_t pudn_descriptor_block_at(const pudn_descriptor *desc, uint64_t offset);
void pudn_descriptor_free(pudn_descriptor *desc);
int32_t pudn_path_is_portable(const char *path);
int32_t pudn_text_is_utf8(const char *text);
int32_t pudn_is_digest_hex(const char *text, size_t len);
int32_t pudn_media_kind_from_name(const char *name);
uint32_t pudn_auto_block_size(uint64_t total_bytes);

/* Share links */
int32_t pudn_link_format(const pudn_parsed_uri *link, pudn_buf *out);
int32_t pudn_web_text_is_valid(const char *text);
int32_t pudn_web_address_is_valid(const char *text);
int32_t pudn_verify_descriptor(const char *json, size_t json_len, const char *root_hex, const char *meta_hex);
int32_t pudn_percent_decode(const char *src, size_t len, char *dst, size_t cap);
void pudn_percent_encode(pudn_buf *buf, const char *text, int32_t keep_slash);

/* An address as a value of a link: plain, but for the mark before the zone of a local one */
void pudn_endpoint_escape(pudn_buf *buf, const char *address);

/* Publisher: called after every block; a non-zero return cancels */
typedef int32_t (*pudn_publish_progress_fn)(void *user, uint64_t done_bytes, uint64_t total_bytes);

/*
 * Publishes files as they would be after a change, without changing them. look
 * sees each file before it is read, and fails to stop; change is then given
 * its bytes as they are read, counted over the whole object.
 */
typedef struct {
  int32_t (*look)(void *user, int fd, const pudn_bundle_file *file);
  void (*change)(void *user, uint64_t offset, uint8_t *data, size_t len);
  void *user;
} pudn_publish_filter;

typedef struct {
  uint32_t block_size;        /* 0 chooses pudn_auto_block_size() */
  const char *name;           /* NULL uses the last component of the input path */
  const uint8_t *signing_seed; /* 32-byte Ed25519 seed, or NULL for unsigned */
  pudn_publish_progress_fn progress;
  void *progress_user;
  const pudn_publish_filter *filter; /* NULL publishes files as they are */
} pudn_publish_options;

int32_t pudn_publish_build(const char *input_path, const pudn_publish_options *options, pudn_descriptor **out);
int32_t pudn_publish_link(const pudn_descriptor *desc, const char *json, size_t len, pudn_parsed_uri *out);
pudn_stream_ctx *pudn_stream_open_memory(
  const char *json,
  size_t len,
  pudn_block_provider_fn provider,
  void *provider_ctx
);
int32_t pudn_write_file_atomic(const char *path, const void *data, size_t len, uint32_t mode);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_FORMAT_H */
