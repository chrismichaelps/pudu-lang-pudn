/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Links and objects.
 */
#include <stdlib.h>
#include <string.h>

#include "digest.h"
#include "wire.h"

#define SCHEME "pudn://v1/"
#define DESCRIPTOR_MOST (16u << 20)

static int no(char why[160], const char *reason) {
  (void)lab_format(why, 160u, "%s", reason);

  return -1;
}

static int is_digest(const char *text) { return strlen(text) == 64u && strspn(text, "0123456789abcdef") == 64u; }

uint16_t endpoint_port(const char *endpoint) {
  const char *colon = strrchr(endpoint, ':');
  char *end = NULL;

  if (colon == NULL || colon == endpoint || colon[1] < '0' || colon[1] > '9') {
    return 0u;
  }

  unsigned long port = strtoul(colon + 1, &end, 10);
  int bracketed = endpoint[0] == '[' ? colon[-1] == ']' && colon - endpoint > 3 : memchr(endpoint, ':', (size_t)(colon - endpoint)) == NULL;

  return *end == '\0' && port > 0u && port <= 65535u && bracketed ? (uint16_t)port : 0u;
}

static int unescape(const char *text, size_t len, char *out, size_t cap) {
  size_t n = 0u;

  for (size_t i = 0u; i < len; ++i) {
    uint8_t c = (uint8_t)text[i];

    if (c == '%') {
      if (i + 2u >= len || lab_unhex(text + i + 1u, 1u, &c) != 0) {
        return -1;
      }

      i += 2u;
    }

    if (c < 0x20u || c == 0x7fu || n + 1u >= cap) {
      return -1;
    }

    out[n++] = (char)c;
  }

  out[n] = '\0';

  return 0;
}

static int good_name(const char *name) { return name[0] != '\0' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0 && strpbrk(name, "/\\") == NULL; }

static int good_web(const char *web) {
  const char *host = strncmp(web, "https://", 8u) == 0 ? web + 8 : strncmp(web, "http://", 7u) == 0 ? web + 7 : NULL;

  return host != NULL && host[0] != '\0' && host[0] != '/' && strpbrk(web, "@#") == NULL;
}

int link_read(const char *text, wire_link *out, char why[160]) {
  int roots = 0;
  int metas = 0;

  memset(out, 0, sizeof(*out));

  if (strncmp(text, SCHEME WIRE_ID, strlen(SCHEME WIRE_ID)) != 0) {
    return no(why, "it is not a link of version 1");
  }

  const char *id = text + strlen(SCHEME WIRE_ID);
  const char *at = strchr(id, '?');

  if (at == NULL || at - id != 64) {
    return no(why, "it has no parameters or a strange object id");
  }

  while (at != NULL && *at != '\0') {
    const char *key = ++at;
    const char *end = strchr(key, '&');
    size_t len = end != NULL ? (size_t)(end - key) : strlen(key);
    const char *equal = (const char *)memchr(key, '=', len);
    char value[WIRE_ENDPOINT] = "";

    at = end;

    if (equal == NULL) {
      continue;
    }

    size_t name = (size_t)(equal - key);
    int read = unescape(equal + 1, len - name - 1u, value, sizeof(value)) == 0;
#define IS(word) (name == strlen(word) && memcmp(key, (word), name) == 0)
    if (IS("root") || IS("meta")) {
      int *seen = IS("root") ? &roots : &metas;

      if (!read || !is_digest(value) || (*seen)++ > 0) {
        return no(why, "a root or meta is wrong or there twice");
      }

      memcpy(IS("root") ? out->root : out->meta, value, 65u);
    } else if (read && IS("name") && good_name(value)) {
      memcpy(out->name, value, sizeof(value));
    } else if (read && IS("peer") && out->peer_count < 8u && endpoint_port(value) != 0u) {
      memcpy(out->peers[out->peer_count++], value, sizeof(value));
    } else if (read && IS("relay") && out->relay_count < 4u && endpoint_port(value) != 0u) {
      memcpy(out->relays[out->relay_count++], value, sizeof(value));
    } else if (read && IS("web") && out->web_count < 4u && good_web(value)) {
      memcpy(out->webs[out->web_count++], value, sizeof(value));
    }
  }

  return roots == 1 && strncmp(id, out->root, 64u) == 0 ? 0 : no(why, "its root is missing or differs from its object id");
}

static void escape(lab_text *out, const char *text, const char *also) {
  for (const char *c = text; *c != '\0'; ++c) {
    int plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("-._~", *c) != NULL || strchr(also, *c) != NULL;

    if (plain) {
      lab_put(out, c, 1u);
    } else {
      lab_printf(out, "%%%02X", (unsigned)(uint8_t)*c);
    }
  }
}

void link_write(lab_text *out, const wire_link *link) {
  lab_printf(out, SCHEME WIRE_ID "%s?root=%s", link->root, link->root);

  if (link->meta[0] != '\0') {
    lab_printf(out, "&meta=%s", link->meta);
  }

  if (link->name[0] != '\0') {
    lab_puts(out, "&name=");
    escape(out, link->name, "");
  }

  for (uint32_t i = 0u; i < link->peer_count; ++i) {
    lab_puts(out, "&peer=");
    escape(out, link->peers[i], ":[]");
  }

  for (uint32_t i = 0u; i < link->relay_count; ++i) {
    lab_puts(out, "&relay=");
    escape(out, link->relays[i], ":[]");
  }

  for (uint32_t i = 0u; i < link->web_count; ++i) {
    lab_puts(out, "&web=");
    escape(out, link->webs[i], "");
  }
}

void merkle_root(const wire_block *blocks, uint32_t count, char out[65]) {
  char (*level)[65] = (char (*)[65])lab_alloc(count, 65u);

  char text[160];

  for (uint32_t i = 0u; i < count; ++i) {
    text[0] = '\0';
    (void)lab_format(text + 1, sizeof(text) - 1u, "PUDN-LEAF-V1|%s", blocks[i].digest);
    sha256_hex(text, 1u + strlen(text + 1), level[i]);
  }

  while (count > 1u) {
    for (uint32_t i = 0u; i < count; i += 2u) {
      if (i + 1u < count) {
        text[0] = '\1';
        (void)lab_format(text + 1, sizeof(text) - 1u, "PUDN-NODE-V1|%s|%s", level[i], level[i + 1u]);
        sha256_hex(text, 1u + strlen(text + 1), level[i / 2u]);
      } else {
        memmove(level[i / 2u], level[i], 65u);
      }
    }

    count = (count + 1u) / 2u;
  }

  memcpy(out, level[0], 65u);
  lab_free(level);
}

void object_make(wire_object *o, const char *name, uint8_t *data, uint64_t size, uint32_t block_size) {
  lab_text *d = &o->descriptor;

  memset(o, 0, sizeof(*o));
  (void)lab_format(o->name, sizeof(o->name), "%s", name);
  o->size = size;
  o->data = data;
  o->block_size = block_size;
  o->count = size == 0u ? 1u : (uint32_t)((size + block_size - 1u) / block_size);
  o->blocks = (wire_block *)lab_alloc(o->count, sizeof(wire_block));

  for (uint32_t i = 0u; i < o->count; ++i) {
    wire_block *b = &o->blocks[i];

    b->offset = (uint64_t)i * block_size;
    b->length = (uint32_t)(size - b->offset < block_size ? size - b->offset : block_size);
    sha256_hex(data + b->offset, b->length, b->digest);
  }

  merkle_root(o->blocks, o->count, o->root);
  lab_printf(d, "{\"formatVersion\":1,\"protocolVersion\":1,\"objectId\":\"" WIRE_ID "%s\",\"merkleRoot\":\"%s\",\"name\":", o->root, o->root);
  json_quote(d, name);
  lab_printf(d, ",\"totalSize\":%llu,\"blockSize\":%u,\"blockCount\":%u,\"files\":[{\"index\":0,\"path\":", (unsigned long long)size, block_size, o->count);
  json_quote(d, name);
  lab_printf(d, ",\"offset\":0,\"length\":%llu,\"kind\":\"binary\",\"mimeType\":\"application/octet-stream\",\"container\":\"binary\"}],\"blocks\":[", (unsigned long long)size);

  for (uint32_t i = 0u; i < o->count; ++i) {
    lab_printf(d, "%s{\"index\":%u,\"offset\":%llu,\"length\":%u,\"digestHex\":\"%s\"}", i > 0u ? "," : "", i, (unsigned long long)o->blocks[i].offset, o->blocks[i].length,
               o->blocks[i].digest);
  }

  lab_puts(d, "]}");
  sha256_hex(d->data, d->len, o->meta);
}

static int good_path(const char *path) {
  const char *part = path;

  if (path[0] == '\0' || path[0] == '/' || strchr(path, '\\') != NULL || (path[0] != '\0' && path[1] == ':')) {
    return 0;
  }

  for (const char *c = path; ; ++c) {
    if ((uint8_t)*c < 0x20u && *c != '\0') {
      return 0;
    }

    if (*c == '/' || *c == '\0') {
      size_t len = (size_t)(c - part);

      if (len == 0u || (len == 1u && part[0] == '.') || (len == 2u && part[0] == '.' && part[1] == '.')) {
        return 0;
      }

      part = c + 1;

      if (*c == '\0') {
        return 1;
      }
    }
  }
}

static int by_text(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

/* No path twice, and none the folder of another */
static int paths_agree(const json *files) {
  const char **paths = (const char **)lab_alloc(files->count, sizeof(*paths));
  uint32_t n = 0u;
  int ok = 1;

  for (const json *f = files->first; f != NULL; f = f->next) {
    paths[n++] = json_str(f, "path", "");
  }

  qsort(paths, n, sizeof(*paths), by_text);

  for (uint32_t i = 0u; i < n; ++i) {
    size_t len = strlen(paths[i]);

    for (uint32_t j = i + 1u; j < n && strncmp(paths[i], paths[j], len) == 0; ++j) {
      ok &= paths[j][len] != '\0' && paths[j][len] != '/';
    }
  }

  lab_free(paths);

  return ok;
}

static uint64_t whole(const json *object, const char *key) {
  uint64_t value = UINT64_MAX;
  const json *m = json_get(object, key);

  return m != NULL && json_is_whole(m, &value) ? value : UINT64_MAX;
}

static int signature_fits(const json *d, const json *files, const wire_object *o, char why[160]);

static int check_descriptor(const json *d, wire_object *o, char why[160]) {
  const json *files = json_get(d, "files");
  const json *blocks = json_get(d, "blocks");
  const char *root = json_str(d, "merkleRoot", "");
  const char *id = json_str(d, "objectId", "");
  uint64_t at = 0u;
  uint32_t n = 0u;

  if (whole(d, "formatVersion") != 1u || whole(d, "protocolVersion") != 1u) {
    return no(why, "its format or protocol is not version 1");
  }

  if (!is_digest(root) || strncmp(id, WIRE_ID, strlen(WIRE_ID)) != 0 || strcmp(id + strlen(WIRE_ID), root) != 0) {
    return no(why, "its object id and root disagree");
  }

  o->size = whole(d, "totalSize");

  uint64_t block = whole(d, "blockSize");

  if (block == 0u || block > WIRE_BLOCK_MOST || o->size > (uint64_t)WIRE_BLOCKS * WIRE_BLOCK_MOST) {
    return no(why, "its sizes are out of range");
  }

  o->block_size = (uint32_t)block;

  if (files == NULL || files->kind != JSON_ARRAY || files->count == 0u || files->count > WIRE_FILES || blocks == NULL || blocks->kind != JSON_ARRAY ||
      blocks->count == 0u || blocks->count > WIRE_BLOCKS || whole(d, "blockCount") != blocks->count) {
    return no(why, "it has too few or too many files or blocks");
  }

  for (const json *f = files->first; f != NULL; f = f->next, ++n) {
    if (whole(f, "index") != n || whole(f, "offset") != at || whole(f, "length") > o->size - at || !good_path(json_str(f, "path", ""))) {
      return no(why, "a file has a wrong place or path");
    }

    at += whole(f, "length");
  }

  if (at != o->size || !paths_agree(files) || !good_name(json_str(d, "name", "")) || strlen(json_str(d, "name", "")) >= sizeof(o->name)) {
    return no(why, "its files or its name do not fit");
  }

  o->count = blocks->count;
  o->blocks = (wire_block *)lab_alloc(o->count, sizeof(wire_block));
  at = 0u;
  n = 0u;

  for (const json *b = blocks->first; b != NULL; b = b->next, ++n) {
    uint64_t left = o->size - at;

    if (whole(b, "index") != n || whole(b, "offset") != at || whole(b, "length") != (left < block ? left : block) || !is_digest(json_str(b, "digestHex", ""))) {
      return no(why, "a block has a wrong place, length or digest");
    }

    o->blocks[n].offset = at;
    o->blocks[n].length = (uint32_t)whole(b, "length");
    memcpy(o->blocks[n].digest, json_str(b, "digestHex", ""), 65u);
    at += o->blocks[n].length;
  }

  if (at != o->size) {
    return no(why, "its blocks do not add up to its size");
  }

  merkle_root(o->blocks, o->count, o->root);

  if (strcmp(o->root, root) != 0) {
    return no(why, "its blocks do not add up to its root");
  }

  int has_key = json_get(d, "publisherKeyHex") != NULL;
  int has_signature = json_get(d, "signatureHex") != NULL;

  (void)lab_format(o->name, sizeof(o->name), "%s", json_str(d, "name", ""));
  o->is_signed = has_key;

  if (has_key != has_signature) {
    return no(why, "it has a key without a signature, or the other way round");
  }

  return has_key ? signature_fits(d, files, o, why) : 0;
}

static int is_hex_of(const char *text, size_t len) { return strlen(text) == 2u * len && strspn(text, "0123456789abcdef") == 2u * len; }

static void put_field(lab_text *text, const char *value) {
  lab_printf(text, "%zu:", strlen(value));
  lab_puts(text, value);
}

static int signature_fits(const json *d, const json *files, const wire_object *o, char why[160]) {
  const char *key_hex = json_str(d, "publisherKeyHex", "");
  const char *signature_hex = json_str(d, "signatureHex", "");
  uint8_t key[32];
  uint8_t signature[64];
  lab_text text = { NULL, 0u, 0u };

  if (!is_hex_of(key_hex, 32u) || !is_hex_of(signature_hex, 64u) || lab_unhex(key_hex, 32u, key) != 0 || lab_unhex(signature_hex, 64u, signature) != 0) {
    return no(why, "its key or signature is not hexadecimal");
  }

  lab_printf(&text, "PUDN-SIG-V1|portable-v1|name=");
  put_field(&text, json_str(d, "name", ""));
  lab_printf(&text, "|size=%llu|block=%u|root=%s|files=%u", (unsigned long long)o->size, o->block_size, o->root, files->count);

  for (const json *f = files->first; f != NULL; f = f->next) {
    lab_printf(&text, ";%llu,%llu,", (unsigned long long)whole(f, "offset"), (unsigned long long)whole(f, "length"));
    put_field(&text, json_str(f, "path", ""));
    lab_puts(&text, ",");
    put_field(&text, json_str(f, "kind", ""));
    lab_puts(&text, ",");
    put_field(&text, json_str(f, "mimeType", ""));
    lab_puts(&text, ",");
    put_field(&text, json_str(f, "container", ""));
  }

  lab_printf(&text, "|pub=%s", key_hex);

  int fits = ed25519_verify(signature, text.data, text.len, key) == 0;

  lab_text_free(&text);

  return fits ? 0 : no(why, "its signature does not fit");
}

int object_read(wire_object *o, const char *text, size_t len, char why[160]) {
  memset(o, 0, sizeof(*o));

  json *d = len <= DESCRIPTOR_MOST ? json_read(text, len, why) : NULL;

  if (d == NULL || d->kind != JSON_OBJECT) {
    json_free(d);

    return len > DESCRIPTOR_MOST ? no(why, "it is too long") : d != NULL ? no(why, "it is not an object") : -1;
  }

  int rc = check_descriptor(d, o, why);

  json_free(d);

  if (rc != 0) {
    object_free(o);

    return -1;
  }

  lab_put(&o->descriptor, text, len);
  sha256_hex(text, len, o->meta);

  return 0;
}

void object_free(wire_object *o) {
  lab_free(o->blocks);
  lab_free(o->data);
  lab_text_free(&o->descriptor);
  memset(o, 0, sizeof(*o));
}

void object_link(const wire_object *o, wire_link *out) {
  memset(out, 0, sizeof(*out));
  memcpy(out->root, o->root, sizeof(out->root));
  memcpy(out->meta, o->meta, sizeof(out->meta));
  memcpy(out->name, o->name, sizeof(out->name));
}

int object_find(const wire_object *o, const char *digest) {
  for (uint32_t i = 0u; i < o->count; ++i) {
    if (memcmp(o->blocks[i].digest, digest, 64u) == 0) {
      return (int)i;
    }
  }

  return -1;
}
