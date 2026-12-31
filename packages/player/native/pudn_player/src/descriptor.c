/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The canonical PUDN v1 descriptor codec. Parsing is verification: a descriptor
 * that comes back from pudn_descriptor_parse() has a consistent block layout,
 * safe relative file paths, a recomputed Merkle root, and, when it carries one,
 * a valid publisher signature.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_accel.h"
#include "pudn_format.h"

#define DEFAULT_MIME "application/octet-stream"
#define DEFAULT_CONTAINER "binary"

static const char HEX_DIGITS[17] = "0123456789abcdef";

int32_t pudn_is_digest_hex(const char *text, size_t len) {
  if (text == NULL || len != 64u) {
    return 0;
  }

  for (size_t i = 0u; i < 64u; ++i) {
    if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) {
      return 0;
    }
  }

  return 1;
}

static int hex_decode(const char *hex, uint8_t *out, size_t out_len) {
  if (hex == NULL || strlen(hex) != out_len * 2u) {
    return 0;
  }

  for (size_t i = 0u; i < out_len * 2u; ++i) {
    const char *hit = strchr(HEX_DIGITS, hex[i]);

    if (hit == NULL) {
      return 0;
    }

    uint8_t digit = (uint8_t)(hit - HEX_DIGITS);

    out[i / 2u] = (i % 2u == 0u) ? (uint8_t)(digit << 4) : (uint8_t)(out[i / 2u] | digit);
  }

  return 1;
}

static void hex_encode(const uint8_t *bytes, size_t len, char *out) {
  for (size_t i = 0u; i < len; ++i) {
    out[i * 2u] = HEX_DIGITS[bytes[i] >> 4];
    out[i * 2u + 1u] = HEX_DIGITS[bytes[i] & 0x0Fu];
  }

  out[len * 2u] = '\0';
}

/*
 * NAME
 *      pudn_path_is_portable - test whether a bundled path is safe to create
 *
 * SYNOPSIS
 *      int32_t pudn_path_is_portable(const char *path);
 *
 * DESCRIPTION
 *      Accepts only relative paths of non-empty segments, none of them "." or
 *      "..", with no backslash, control character, or drive prefix, that is
 *      well-formed UTF-8 and fits pudn_bundle_file.rel_path. A descriptor from a stranger can therefore
 *      never name a file outside its own download folder (CWE-22).
 *
 * RETURN VALUE
 *      Returns 1 when safe, 0 otherwise.
 */
int32_t pudn_path_is_portable(const char *path) {
  if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(((pudn_bundle_file *)0)->rel_path) ||
      path[1] == ':' || !pudn_text_is_utf8(path)) {
    return 0;
  }

  const char *segment = path;

  for (const char *p = path;; ++p) {
    unsigned char c = (unsigned char)*p;

    if (c == '/' || c == '\0') {
      size_t len = (size_t)(p - segment);

      if (len == 0u || (len == 1u && segment[0] == '.') || (len == 2u && segment[0] == '.' && segment[1] == '.')) {
        return 0;
      }

      if (c == '\0') {
        return 1;
      }

      segment = p + 1;
    } else if (c < 0x20u || c == 0x7Fu || c == '\\') {
      return 0;
    }
  }
}

int32_t pudn_media_kind_from_name(const char *name) {
  for (int32_t kind = PUDN_MEDIA_VIDEO; name != NULL && kind <= PUDN_MEDIA_BINARY; ++kind) {
    if (strcmp(pudn_media_kind_name(kind), name) == 0) {
      return kind;
    }
  }

  return PUDN_MEDIA_BINARY;
}

/*
 * NAME
 *      pudn_auto_block_size - choose the default block size for an object
 *
 * SYNOPSIS
 *      uint32_t pudn_auto_block_size(uint64_t total_bytes);
 *
 * DESCRIPTION
 *      Doubles from 16 KiB until the object fits PUDN_AUTO_BLOCK_TARGET blocks
 *      or the 4 MiB cap is reached, which keeps descriptors small enough to
 *      resolve quickly from a link.
 */
uint32_t pudn_auto_block_size(uint64_t total_bytes) {
  uint32_t size = PUDN_PLAYER_DEFAULT_BLOCK_BYTES;

  while (size < PUDN_PLAYER_MAX_BLOCK_BYTES && total_bytes / size >= PUDN_AUTO_BLOCK_TARGET) {
    size *= 2u;
  }

  return size;
}

void pudn_descriptor_free(pudn_descriptor *desc) {
  if (desc != NULL) {
    free(desc->files);
    free(desc->offsets);
    free(desc->digests);
    free(desc);
  }
}

static void put_field(pudn_buf *buf, const char *text) {
  pudn_buf_printf(buf, "%zu:", strlen(text));
  pudn_buf_text(buf, text);
}

/* Strings are length-prefixed so no two descriptors share one signed message */
static void signed_message(const pudn_descriptor *desc, pudn_buf *out) {
  pudn_buf_text(out, PUDN_SIGNATURE_DOMAIN "|portable-v1|name=");
  put_field(out, desc->name);
  pudn_buf_printf(out, "|size=%llu|block=%u|root=%s|files=%u",
                  (unsigned long long)desc->total_bytes, desc->block_size, desc->merkle_root, desc->file_count);

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    const pudn_bundle_file *f = &desc->files[i];

    pudn_buf_printf(out, ";%llu,%llu,", (unsigned long long)f->offset, (unsigned long long)f->length);
    put_field(out, f->rel_path);
    pudn_buf_text(out, ",");
    put_field(out, pudn_media_kind_name(f->kind));
    pudn_buf_text(out, ",");
    put_field(out, f->mime_type);
    pudn_buf_text(out, ",");
    put_field(out, f->container);
  }

  pudn_buf_printf(out, "|pub=%s", desc->publisher_key);
}

/*
 * NAME
 *      pudn_descriptor_sign - attach a publisher signature
 *
 * SYNOPSIS
 *      int32_t pudn_descriptor_sign(pudn_descriptor *desc, const uint8_t seed[32]);
 *
 * DESCRIPTION
 *      Derives the Ed25519 public key from seed and signs the name, sizes,
 *      Merkle root, and complete file table under PUDN_SIGNATURE_DOMAIN.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK, or an error code.
 */
int32_t pudn_descriptor_sign(pudn_descriptor *desc, const uint8_t seed[32]) {
  uint8_t key[32];
  uint8_t sig[64];

  if (desc == NULL || seed == NULL || pudn_accel_ed25519_pubkey_raw(key, seed) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_ARG;
  }

  hex_encode(key, sizeof(key), desc->publisher_key);

  pudn_buf msg = { NULL, 0u, 0u, 0 };

  signed_message(desc, &msg);

  int32_t rc = msg.failed ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_OK;

  if (rc == PUDN_PLAYER_OK &&
      pudn_accel_ed25519_sign_raw(sig, (const uint8_t *)msg.data, msg.len, seed) != PUDN_RC_OK) {
    rc = PUDN_PLAYER_ERR_INTEGRITY;
  }

  pudn_buf_free(&msg);

  if (rc == PUDN_PLAYER_OK) {
    hex_encode(sig, sizeof(sig), desc->signature);
    desc->is_signed = 1;
  }

  return rc;
}

static int32_t verify_signature(const pudn_descriptor *desc) {
  uint8_t key[32];
  uint8_t sig[64];

  if (!hex_decode(desc->publisher_key, key, sizeof(key)) || !hex_decode(desc->signature, sig, sizeof(sig))) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  pudn_buf msg = { NULL, 0u, 0u, 0 };

  signed_message(desc, &msg);

  int32_t rc = msg.failed ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_OK;

  if (rc == PUDN_PLAYER_OK &&
      pudn_accel_ed25519_verify_raw(sig, (const uint8_t *)msg.data, msg.len, key) != PUDN_RC_OK) {
    rc = PUDN_PLAYER_ERR_INTEGRITY;
  }

  pudn_buf_free(&msg);

  return rc;
}

static int copy_text(char *dst, size_t cap, const char *src) {
  if (src == NULL || strlen(src) >= cap) {
    return 0;
  }

  memcpy(dst, src, strlen(src) + 1u);

  return 1;
}

static int32_t parse_blocks(const pudn_json_doc *doc, const pudn_json_node *body, pudn_descriptor *desc) {
  const pudn_json_node *blocks = pudn_json_get(doc, body, "blocks");

  if (blocks == NULL || blocks->kind != PUDN_JSON_ARRAY || blocks->count == 0u ||
      blocks->count > PUDN_PLAYER_MAX_BLOCKS) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  desc->block_count = blocks->count;
  desc->digests = (char (*)[65])calloc(blocks->count, 65u);
  desc->offsets = (uint64_t *)calloc((size_t)blocks->count + 1u, sizeof(uint64_t));

  char *leaves = (char *)malloc((size_t)blocks->count * 64u);

  if (desc->digests == NULL || desc->offsets == NULL || leaves == NULL) {
    free(leaves);

    return PUDN_PLAYER_ERR_OOM;
  }

  uint32_t i = 0u;
  uint64_t cursor = 0u;
  uint64_t first_len = 0u;
  int uniform = 1;

  for (const pudn_json_node *b = pudn_json_first(doc, blocks); b != NULL; b = pudn_json_next(doc, b), ++i) {
    uint64_t index = 0u, offset = 0u, length = 0u;
    const char *digest = pudn_json_str(doc, b, "digestHex");

    if (pudn_json_u64(doc, b, "index", &index) != PUDN_PLAYER_OK || index != i ||
        pudn_json_u64(doc, b, "offset", &offset) != PUDN_PLAYER_OK || offset != cursor ||
        pudn_json_u64(doc, b, "length", &length) != PUDN_PLAYER_OK || length > PUDN_PLAYER_MAX_BLOCK_BYTES ||
        (length == 0u && blocks->count != 1u) ||
        digest == NULL || !pudn_is_digest_hex(digest, strlen(digest))) {
      free(leaves);

      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    if (i == 0u) {
      first_len = length;
    } else if (length > first_len || (length < first_len && i + 1u < blocks->count)) {
      uniform = 0;
    }

    if (length > desc->max_block_bytes) {
      desc->max_block_bytes = (uint32_t)length;
    }

    memcpy(desc->digests[i], digest, 65u);
    memcpy(leaves + (size_t)i * 64u, digest, 64u);
    desc->offsets[i] = cursor;
    cursor += length;
  }

  desc->offsets[i] = cursor;

  uint64_t declared = 0u;
  char root[65];
  int32_t rc = pudn_secure_merkle_root_hex(leaves, desc->block_count, root);

  free(leaves);

  if (rc != PUDN_PLAYER_OK || strcmp(root, desc->merkle_root) != 0 || cursor != desc->total_bytes) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  if (pudn_json_u64(doc, body, "blockCount", &declared) == PUDN_PLAYER_OK && declared != desc->block_count) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  desc->block_size = uniform ? (uint32_t)first_len : 0u;

  if (pudn_json_u64(doc, body, "blockSize", &declared) == PUDN_PLAYER_OK) {
    /* A single short block still reports the size the publisher cut with */
    if (!uniform || declared == 0u || declared > PUDN_PLAYER_MAX_BLOCK_BYTES ||
        (declared != first_len && (desc->block_count > 1u || declared < first_len))) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    desc->block_size = (uint32_t)declared;
  }

  return PUDN_PLAYER_OK;
}

static int cmp_path(const void *a, const void *b) {
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Reject a path listed twice, and a path that is also the folder of another */
static int32_t check_paths_distinct(const pudn_descriptor *desc) {
  const char **paths = (const char **)malloc((size_t)desc->file_count * sizeof(*paths));

  if (paths == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    paths[i] = desc->files[i].rel_path;
  }

  qsort(paths, desc->file_count, sizeof(*paths), cmp_path);

  int32_t rc = PUDN_PLAYER_OK;

  for (uint32_t i = 0u; rc == PUDN_PLAYER_OK && i < desc->file_count; ++i) {
    size_t len = strlen(paths[i]);

    for (uint32_t j = i + 1u; j < desc->file_count && strncmp(paths[i], paths[j], len) == 0; ++j) {
      if (paths[j][len] == '\0' || paths[j][len] == '/') {
        rc = PUDN_PLAYER_ERR_INTEGRITY;
        break;
      }
    }
  }

  free(paths);

  return rc;
}

static int32_t parse_files(const pudn_json_doc *doc, const pudn_json_node *body, pudn_descriptor *desc) {
  const pudn_json_node *files = pudn_json_get(doc, body, "files");
  uint32_t count = (files != NULL && files->kind == PUDN_JSON_ARRAY) ? files->count : 0u;

  if (count > PUDN_PLAYER_MAX_BUNDLE_FILES || (files != NULL && count == 0u)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  desc->file_count = count > 0u ? count : 1u;
  desc->files = (pudn_bundle_file *)calloc(desc->file_count, sizeof(pudn_bundle_file));

  if (desc->files == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  if (count == 0u) {
    /* The signed manifest envelope names one object and has no file table */
    pudn_media_info info;
    pudn_bundle_file *f = &desc->files[0];

    if (!pudn_path_is_portable(desc->name)) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    memset(&info, 0, sizeof(info));
    (void)pudn_media_probe_buf(NULL, 0u, desc->name, &info);
    f->length = desc->total_bytes;
    f->kind = info.kind != PUDN_MEDIA_UNKNOWN ? info.kind : PUDN_MEDIA_BINARY;
    f->browser_playable = info.browser_playable;
    (void)copy_text(f->rel_path, sizeof(f->rel_path), desc->name);
    (void)copy_text(f->mime_type, sizeof(f->mime_type), info.mime_type[0] != '\0' ? info.mime_type : DEFAULT_MIME);
    (void)copy_text(f->container, sizeof(f->container), info.container[0] != '\0' ? info.container : DEFAULT_CONTAINER);

    return PUDN_PLAYER_OK;
  }

  uint64_t cursor = 0u;
  uint32_t i = 0u;

  for (const pudn_json_node *n = pudn_json_first(doc, files); n != NULL; n = pudn_json_next(doc, n), ++i) {
    pudn_bundle_file *f = &desc->files[i];
    const char *path = pudn_json_str(doc, n, "path");
    const char *mime = pudn_json_str(doc, n, "mimeType");
    const char *container = pudn_json_str(doc, n, "container");
    uint64_t index = i;

    f->index = i;

    if (!pudn_path_is_portable(path) ||
        (pudn_json_get(doc, n, "index") != NULL && pudn_json_u64(doc, n, "index", &index) != PUDN_PLAYER_OK) ||
        index != i ||
        pudn_json_u64(doc, n, "offset", &f->offset) != PUDN_PLAYER_OK || f->offset != cursor ||
        pudn_json_u64(doc, n, "length", &f->length) != PUDN_PLAYER_OK || f->length > desc->total_bytes - cursor ||
        !copy_text(f->rel_path, sizeof(f->rel_path), path) ||
        !copy_text(f->mime_type, sizeof(f->mime_type), mime != NULL ? mime : DEFAULT_MIME) ||
        !copy_text(f->container, sizeof(f->container), container != NULL ? container : DEFAULT_CONTAINER)) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    for (const char *c = f->mime_type; *c != '\0'; ++c) {
      if ((unsigned char)*c < 0x20u || (unsigned char)*c >= 0x7Fu) {
        return PUDN_PLAYER_ERR_INTEGRITY; /* Becomes a response header (CWE-113) */
      }
    }

    f->kind = pudn_media_kind_from_name(pudn_json_str(doc, n, "kind"));

    pudn_media_info info;

    memset(&info, 0, sizeof(info));
    (void)pudn_media_probe_buf(NULL, 0u, path, &info);
    f->browser_playable = (f->kind == PUDN_MEDIA_AUDIO || f->kind == PUDN_MEDIA_IMAGE || f->kind == PUDN_MEDIA_SUBTITLE) ? 1
      : f->kind == PUDN_MEDIA_VIDEO ? (strcmp(f->container, "mkv") != 0 && strcmp(f->container, "avi") != 0)
      : info.browser_playable;
    cursor += f->length;
  }

  if (cursor != desc->total_bytes) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  return check_paths_distinct(desc);
}

static int32_t parse_body(const pudn_json_doc *doc, pudn_descriptor *desc) {
  const pudn_json_node *top = pudn_json_root(doc);
  const pudn_json_node *manifest = pudn_json_get(doc, top, "manifest");
  const pudn_json_node *body = manifest != NULL ? manifest : top;
  uint64_t format = 0u, protocol = 0u;
  const char *root = pudn_json_str(doc, body, "merkleRoot");
  const char *id = pudn_json_str(doc, top, "objectId");

  if (pudn_json_u64(doc, top, "formatVersion", &format) != PUDN_PLAYER_OK || format != PUDN_FORMAT_VERSION ||
      pudn_json_u64(doc, top, "protocolVersion", &protocol) != PUDN_PLAYER_OK || protocol != PUDN_FORMAT_VERSION ||
      root == NULL || !pudn_is_digest_hex(root, strlen(root)) ||
      pudn_json_u64(doc, body, "totalSize", &desc->total_bytes) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  memcpy(desc->merkle_root, root, 65u);
  snprintf(desc->object_id, sizeof(desc->object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, desc->merkle_root);

  if (id == NULL || strcmp(id, desc->object_id) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  const char *name = pudn_json_str(doc, body, "name");

  if (name != NULL && (!pudn_path_is_portable(name) || !copy_text(desc->name, sizeof(desc->name), name))) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  if (name != NULL && manifest == NULL && strchr(name, '/') != NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  int32_t rc = parse_blocks(doc, body, desc);

  if (rc == PUDN_PLAYER_OK) {
    rc = parse_files(doc, body, desc);
  }

  if (rc != PUDN_PLAYER_OK) {
    return rc;
  }

  if (desc->name[0] == '\0' || strchr(desc->name, '/') != NULL) {
    /* Descriptors written before names existed take the file's own name */
    const char *slash = strrchr(desc->files[0].rel_path, '/');

    if (desc->file_count == 1u) {
      snprintf(desc->name, sizeof(desc->name), "%s", slash != NULL ? slash + 1 : desc->files[0].rel_path);
    } else {
      snprintf(desc->name, sizeof(desc->name), "pudn-%.12s", desc->merkle_root);
    }
  }

  const pudn_json_node *key = pudn_json_get(doc, top, "publisherKeyHex");
  const pudn_json_node *sig = pudn_json_get(doc, top, "signatureHex");

  if (manifest != NULL || (key == NULL && sig == NULL)) {
    return PUDN_PLAYER_OK;
  }

  if (!copy_text(desc->publisher_key, sizeof(desc->publisher_key), pudn_json_str(doc, top, "publisherKeyHex")) ||
      !copy_text(desc->signature, sizeof(desc->signature), pudn_json_str(doc, top, "signatureHex")) ||
      verify_signature(desc) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  desc->is_signed = 1;

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_descriptor_parse - decode and fully verify a .pudn descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_descriptor_parse(const char *json, size_t len,
 *                                    pudn_descriptor **out);
 *
 * DESCRIPTION
 *      Reads either v1 shape: the portable descriptor, or the signed manifest
 *      envelope written by the protocol core. Checks versions, block layout,
 *      file table, path safety, the recomputed Merkle root, and the publisher
 *      signature of a portable descriptor.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK and a descriptor to release with
 *      pudn_descriptor_free(), or an error code.
 */
int32_t pudn_descriptor_parse(const char *json, size_t len, pudn_descriptor **out) {
  if (json == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  *out = NULL;

  pudn_json_doc *doc = pudn_json_parse(json, len);

  if (doc == NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  pudn_descriptor *desc = (pudn_descriptor *)calloc(1u, sizeof(*desc));
  int32_t rc = desc != NULL ? parse_body(doc, desc) : PUDN_PLAYER_ERR_OOM;

  pudn_json_free(doc);

  if (rc != PUDN_PLAYER_OK) {
    pudn_descriptor_free(desc);

    return rc;
  }

  *out = desc;

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_descriptor_load - read and verify a descriptor file
 *
 * SYNOPSIS
 *      int32_t pudn_descriptor_load(const char *path, char **out_json,
 *                                   size_t *out_len, pudn_descriptor **out);
 *
 * DESCRIPTION
 *      out_json and out_len may be NULL; otherwise they receive the exact file
 *      bytes, which the caller frees. Those bytes are what a link's meta digest
 *      commits to.
 */
int32_t pudn_descriptor_load(const char *path, char **out_json, size_t *out_len, pudn_descriptor **out) {
  FILE *fp = path != NULL ? fopen(path, "rb") : NULL;

  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
  char *json = NULL;
  int32_t rc = PUDN_PLAYER_ERR_IO;

  if (size > 0 && (size_t)size <= PUDN_MAX_DESC_BYTES && fseek(fp, 0, SEEK_SET) == 0) {
    json = (char *)malloc((size_t)size + 1u);

    if (json != NULL && fread(json, 1u, (size_t)size, fp) == (size_t)size) {
      json[size] = '\0';
      rc = pudn_descriptor_parse(json, (size_t)size, out);
    }
  }

  fclose(fp);

  if (rc != PUDN_PLAYER_OK || out_json == NULL) {
    free(json);
    json = NULL;
  }

  if (rc == PUDN_PLAYER_OK && out_json != NULL) {
    *out_json = json;

    if (out_len != NULL) {
      *out_len = (size_t)size;
    }
  }

  return rc;
}

/*
 * NAME
 *      pudn_descriptor_encode - write the portable v1 descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_descriptor_encode(const pudn_descriptor *desc, pudn_buf *out);
 *
 * DESCRIPTION
 *      Output is deterministic: publishing the same bytes under the same names
 *      always yields the same document and so the same link.
 */
int32_t pudn_descriptor_encode(const pudn_descriptor *desc, pudn_buf *out) {
  if (desc == NULL || out == NULL || desc->block_size == 0u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_buf_printf(out, "{\"formatVersion\":%u,\"protocolVersion\":%u,\"objectId\":\"%s\",\"merkleRoot\":\"%s\",\"name\":",
                  PUDN_FORMAT_VERSION, PUDN_FORMAT_VERSION, desc->object_id, desc->merkle_root);
  pudn_buf_json(out, desc->name);
  pudn_buf_printf(out, ",\"totalSize\":%llu,\"blockSize\":%u,\"blockCount\":%u,\"files\":[",
                  (unsigned long long)desc->total_bytes, desc->block_size, desc->block_count);

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    const pudn_bundle_file *f = &desc->files[i];

    pudn_buf_printf(out, "%s{\"index\":%u,\"path\":", i == 0u ? "" : ",", i);
    pudn_buf_json(out, f->rel_path);
    pudn_buf_printf(out, ",\"offset\":%llu,\"length\":%llu,\"kind\":\"%s\",\"mimeType\":",
                    (unsigned long long)f->offset, (unsigned long long)f->length, pudn_media_kind_name(f->kind));
    pudn_buf_json(out, f->mime_type);
    pudn_buf_text(out, ",\"container\":");
    pudn_buf_json(out, f->container);
    pudn_buf_text(out, "}");
  }

  pudn_buf_text(out, "]");

  if (desc->is_signed) {
    pudn_buf_printf(out, ",\"publisherKeyHex\":\"%s\",\"signatureHex\":\"%s\"", desc->publisher_key, desc->signature);
  }

  pudn_buf_text(out, ",\"blocks\":[");

  for (uint32_t i = 0u; i < desc->block_count; ++i) {
    pudn_buf_printf(out, "%s{\"index\":%u,\"offset\":%llu,\"length\":%llu,\"digestHex\":\"%s\"}",
                    i == 0u ? "" : ",", i, (unsigned long long)desc->offsets[i],
                    (unsigned long long)(desc->offsets[i + 1u] - desc->offsets[i]), desc->digests[i]);
  }

  pudn_buf_text(out, "]}\n");

  return out->failed ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_OK;
}

/* Index of the block holding byte offset; offset must be below total_bytes */
uint32_t pudn_descriptor_block_at(const pudn_descriptor *desc, uint64_t offset) {
  if (desc->block_size > 0u) {
    return (uint32_t)(offset / desc->block_size);
  }

  uint32_t lo = 0u;
  uint32_t hi = desc->block_count - 1u;

  while (lo < hi) {
    uint32_t mid = lo + (hi - lo + 1u) / 2u;

    if (desc->offsets[mid] <= offset) {
      lo = mid;
    } else {
      hi = mid - 1u;
    }
  }

  return lo;
}
