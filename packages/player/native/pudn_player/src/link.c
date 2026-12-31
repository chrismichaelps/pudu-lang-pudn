/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The pudn:// share link. A link commits to the content through root and to
 * everything else a descriptor says (names, sizes, types) through meta, the
 * SHA-256 of the exact descriptor bytes.
 */
#include <stdio.h>
#include <string.h>
#include "pudn_format.h"
#include "pudn_net.h"

typedef struct {
  const char *key;
  int32_t (*read)(pudn_parsed_uri *out, const char *value);
} link_param;

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';

  if (c >= 'a' && c <= 'f') return c - 'a' + 10;

  if (c >= 'A' && c <= 'F') return c - 'A' + 10;

  return -1;
}

/*
 * NAME
 *      pudn_percent_decode - decode one URI component
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK, or PUDN_PLAYER_ERR_ARG on a broken escape, an
 *      encoded NUL, or a result that does not fit cap.
 */
int32_t pudn_percent_decode(const char *src, size_t len, char *dst, size_t cap) {
  size_t w = 0u;
  size_t step = 1u;

  for (size_t i = 0u; i < len; i += step) {
    char c = src[i];

    step = c == '%' ? 3u : 1u;

    if (c == '%') {
      int hi = i + 2u < len ? hex_nibble(src[i + 1u]) : -1;
      int lo = i + 2u < len ? hex_nibble(src[i + 2u]) : -1;

      if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) {
        return PUDN_PLAYER_ERR_ARG;
      }

      c = (char)((hi << 4) | lo);
    }

    if (w + 1u >= cap) {
      return PUDN_PLAYER_ERR_ARG;
    }

    dst[w++] = c;
  }

  if (cap == 0u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  dst[w] = '\0';

  return PUDN_PLAYER_OK;
}

/* Append text to buf, escaping everything outside the RFC 3986 unreserved set */
void pudn_percent_encode(pudn_buf *buf, const char *text, int32_t keep_slash) {
  for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
    int plain = (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                *p == '-' || *p == '_' || *p == '.' || *p == '~' || (keep_slash && *p == '/');

    if (plain) {
      pudn_buf_put(buf, (const char *)p, 1u);
    } else {
      pudn_buf_printf(buf, "%%%02X", (unsigned)*p);
    }
  }
}

void pudn_endpoint_escape(pudn_buf *buf, const char *address) {
  for (const char *p = address; *p != '\0'; ++p) {
    pudn_buf_put(buf, *p == '%' ? "%25" : p, *p == '%' ? 3u : 1u);
  }
}

static int32_t read_digest(char out[65], const char *value) {
  if (out[0] != '\0' || !pudn_is_digest_hex(value, strlen(value))) {
    return PUDN_PLAYER_ERR_ARG; /* A repeated digest is ambiguous */
  }

  memcpy(out, value, 65u);

  return PUDN_PLAYER_OK;
}

static int32_t read_root(pudn_parsed_uri *out, const char *value) {
  return read_digest(out->root_hex, value);
}

static int32_t read_meta(pudn_parsed_uri *out, const char *value) {
  return read_digest(out->meta_hex, value);
}

static int32_t read_name(pudn_parsed_uri *out, const char *value) {
  /* Only a display hint until the descriptor arrives, so a bad one is dropped */
  if (strlen(value) < sizeof(out->name) && pudn_path_is_portable(value) && strchr(value, '/') == NULL) {
    memcpy(out->name, value, strlen(value) + 1u);
  }

  return PUDN_PLAYER_OK;
}

static int32_t read_peer(pudn_parsed_uri *out, const char *value) {
  pudn_endpoint ep;

  if (out->peer_count < PUDN_URI_MAX_PEERS && pudn_endpoint_parse(value, &ep) == PUDN_PLAYER_OK) {
    pudn_endpoint_format(&ep, out->peers[out->peer_count++]);
  }

  return PUDN_PLAYER_OK;
}

static int32_t read_relay(pudn_parsed_uri *out, const char *value) {
  pudn_endpoint ep;

  if (out->relay_count < PUDN_URI_MAX_RELAYS && pudn_endpoint_parse(value, &ep) == PUDN_PLAYER_OK) {
    pudn_endpoint_format(&ep, out->relays[out->relay_count++]);
  }

  return PUDN_PLAYER_OK;
}

/* Plain visible ASCII that needs no quoting anywhere, starting with a web scheme */
int32_t pudn_web_text_is_valid(const char *text) {
  size_t scheme = strncmp(text, "https://", 8u) == 0 ? 8u : strncmp(text, "http://", 7u) == 0 ? 7u : 0u;

  for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
    if (*p <= ' ' || *p >= 0x7Fu || strchr("\"<>\\^\x60{|}", *p) != NULL) {
      return 0;
    }
  }

  size_t authority = scheme > 0u ? strcspn(text + scheme, "/?#") : 0u;

  return authority > 0u && memchr(text + scheme, '@', authority) == NULL;
}

/* Where a link may say that a web server keeps the files */
int32_t pudn_web_address_is_valid(const char *text) {
  return strlen(text) < PUDN_URI_SOURCE_BYTES && strchr(text, '#') == NULL && pudn_web_text_is_valid(text);
}

static int32_t read_source(pudn_parsed_uri *out, const char *value) {
  if (out->source_count < PUDN_URI_MAX_SOURCES && pudn_web_address_is_valid(value)) {
    memcpy(out->sources[out->source_count++], value, strlen(value) + 1u);
  }

  return PUDN_PLAYER_OK;
}

static const link_param LINK_PARAMS[] = {
  { "root", read_root },
  { "meta", read_meta },
  { "name", read_name },
  { "peer", read_peer },
  { "relay", read_relay },
  { "web", read_source }
};

/*
 * NAME
 *      pudn_uri_parse - parse and validate a pudn://v1/ share link
 *
 * SYNOPSIS
 *      int32_t pudn_uri_parse(const char *uri, pudn_parsed_uri *out);
 *
 * DESCRIPTION
 *      Requires a root digest that agrees with the object ID, and accepts an
 *      optional meta digest, a display name, and bounded peer, relay, and web
 *      hints. Malformed hints and unknown parameters are ignored.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK, PUDN_PLAYER_ERR_ARG on a malformed link, or
 *      PUDN_PLAYER_ERR_INTEGRITY when object ID and root disagree.
 */
int32_t pudn_uri_parse(const char *uri, pudn_parsed_uri *out) {
  if (uri == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(out, 0, sizeof(*out));

  size_t prefix = strlen(PUDN_LINK_PREFIX);

  if (strncmp(uri, PUDN_LINK_PREFIX, prefix) != 0) {
    return PUDN_PLAYER_ERR_ARG;
  }

  const char *id = uri + prefix;
  const char *query = strchr(id, '?');

  if (query == NULL || query == id ||
      pudn_percent_decode(id, (size_t)(query - id), out->object_id, sizeof(out->object_id)) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_ARG;
  }

  for (const char *p = query; p != NULL;) {
    ++p;

    const char *amp = strchr(p, '&');
    size_t len = amp != NULL ? (size_t)(amp - p) : strlen(p);

    for (size_t i = 0u; i < sizeof(LINK_PARAMS) / sizeof(LINK_PARAMS[0]); ++i) {
      size_t klen = strlen(LINK_PARAMS[i].key);
      char value[256];

      if (len <= klen || strncmp(p, LINK_PARAMS[i].key, klen) != 0 || p[klen] != '=') {
        continue;
      }

      if (pudn_percent_decode(p + klen + 1u, len - klen - 1u, value, sizeof(value)) != PUDN_PLAYER_OK) {
        value[0] = '\0';
      }

      if (LINK_PARAMS[i].read(out, value) != PUDN_PLAYER_OK) {
        return PUDN_PLAYER_ERR_ARG;
      }

      break;
    }

    p = amp;
  }

  if (out->root_hex[0] == '\0') {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t plen = strlen(PUDN_OBJECT_ID_PREFIX);

  if (strncmp(out->object_id, PUDN_OBJECT_ID_PREFIX, plen) != 0) {
    return PUDN_PLAYER_ERR_ARG;
  }

  return strcmp(out->object_id + plen, out->root_hex) == 0 ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;
}

/*
 * NAME
 *      pudn_link_format - write the share link for a descriptor
 *
 * SYNOPSIS
 *      int32_t pudn_link_format(const pudn_parsed_uri *link, pudn_buf *out);
 *
 * DESCRIPTION
 *      Exact inverse of pudn_uri_parse(). Empty meta and name are left out.
 */
int32_t pudn_link_format(const pudn_parsed_uri *link, pudn_buf *out) {
  if (link == NULL || out == NULL || !pudn_is_digest_hex(link->root_hex, strlen(link->root_hex))) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_buf_printf(out, "%s%s%s?root=%s", PUDN_LINK_PREFIX, PUDN_OBJECT_ID_PREFIX, link->root_hex, link->root_hex);

  if (link->meta_hex[0] != '\0') {
    pudn_buf_printf(out, "&meta=%s", link->meta_hex);
  }

  if (link->name[0] != '\0') {
    pudn_buf_text(out, "&name=");
    pudn_percent_encode(out, link->name, 0);
  }

  for (uint32_t i = 0u; i < link->peer_count; ++i) {
    pudn_buf_text(out, "&peer=");
    pudn_endpoint_escape(out, link->peers[i]);
  }

  for (uint32_t i = 0u; i < link->relay_count; ++i) {
    pudn_buf_text(out, "&relay=");
    pudn_endpoint_escape(out, link->relays[i]);
  }

  for (uint32_t i = 0u; i < link->source_count; ++i) {
    pudn_buf_text(out, "&web=");
    pudn_percent_encode(out, link->sources[i], 0);
  }

  return out->failed ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_verify_descriptor_root - check a descriptor against a trusted root
 *
 * SYNOPSIS
 *      int32_t pudn_verify_descriptor_root(const char *json, size_t json_len,
 *                                          const char expected_root[65]);
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK when the descriptor is valid and its recomputed
 *      Merkle root equals expected_root, or an error code.
 */
int32_t pudn_verify_descriptor_root(const char *json, size_t json_len, const char expected_root[65]) {
  return pudn_verify_descriptor(json, json_len, expected_root, NULL);
}

/* As above, and when meta_hex is given the exact bytes must hash to it too */
int32_t pudn_verify_descriptor(const char *json, size_t json_len, const char *root_hex, const char *meta_hex) {
  if (json == NULL || json_len == 0u || root_hex == NULL || !pudn_is_digest_hex(root_hex, strlen(root_hex))) {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (meta_hex != NULL && meta_hex[0] != '\0') {
    char actual[65];

    if (pudn_secure_sha256_hex((const uint8_t *)json, json_len, actual) != PUDN_PLAYER_OK ||
        strcmp(actual, meta_hex) != 0) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
  }

  pudn_descriptor *desc = NULL;
  int32_t rc = pudn_descriptor_parse(json, json_len, &desc);

  if (rc == PUDN_PLAYER_OK && strcmp(desc->merkle_root, root_hex) != 0) {
    rc = PUDN_PLAYER_ERR_INTEGRITY;
  }

  pudn_descriptor_free(desc);

  return rc;
}
