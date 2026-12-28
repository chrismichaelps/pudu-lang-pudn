/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200112L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define PEER_MAGIC "PUDN"
#define PEER_REQ_BYTES 68u /* 4-byte magic + 64-byte hex block digest */
#define PEER_IO_TIMEOUT_SEC 3

static void set_peer_socket_timeouts(int fd) {
  struct timeval tv;
  tv.tv_sec = PEER_IO_TIMEOUT_SEC;
  tv.tv_usec = 0;
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static int send_all(int fd, const uint8_t *buf, size_t len) {
  size_t sent = 0u;
  while (sent < len) {
    ssize_t n = send(fd, buf + sent, len - sent, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    sent += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

static int recv_all(int fd, uint8_t *buf, size_t len) {
  size_t got = 0u;
  while (got < len) {
    ssize_t n = recv(fd, buf + got, len - got, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    got += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_peer_listen_addr - bind a POSIX TCP socket on loopback or LAN
 *
 * SYNOPSIS
 *      int32_t pudn_peer_listen_addr(uint16_t port, int32_t allow_lan,
 *                                    uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Creates an IPv4 TCP listener on 127.0.0.1 (when allow_lan == 0) or
 *      0.0.0.0 (when allow_lan != 0) for LAN casting and peer exchange.
 *
 * RETURN VALUE
 *      Returns the listening socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_peer_listen_addr(uint16_t port, int32_t allow_lan, uint16_t *bound_port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  set_peer_socket_timeouts(fd);
  int yes = 1;
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = allow_lan ? htonl(INADDR_ANY) : htonl(PUDN_PLAYER_LOOPBACK_IPV4);
  addr.sin_port = htons(port);

  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 16) != 0) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  if (bound_port != NULL) {
    socklen_t alen = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &alen) == 0) {
      *bound_port = ntohs(addr.sin_port);
    }
  }
  return (int32_t)fd;
}

/*
 * NAME
 *      pudn_peer_listen - bind a loopback POSIX TCP socket for peer exchange
 *
 * SYNOPSIS
 *      int32_t pudn_peer_listen(uint16_t port, uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Convenience wrapper around pudn_peer_listen_addr(port, 0, bound_port).
 *
 * RETURN VALUE
 *      Returns the listening socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_peer_listen(uint16_t port, uint16_t *bound_port) {
  return pudn_peer_listen_addr(port, 0, bound_port);
}

/*
 * NAME
 *      pudn_peer_serve_once - accept one peer request and serve a verified block
 *
 * SYNOPSIS
 *      int32_t pudn_peer_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Reads a 68-byte request ("PUDN" + 64-byte SHA-256 hex digest), locates
 *      the matching block in ctx, verifies it through pudn_stream_read_range(),
 *      and writes a 4-byte big-endian length header followed by raw block bytes.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_NET / ERR_ARG.
 */
int32_t pudn_peer_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx) {
  if (listen_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int cfd = accept(listen_fd, NULL, NULL);
  if (cfd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  set_peer_socket_timeouts(cfd);

  uint8_t req[PEER_REQ_BYTES];
  if (recv_all(cfd, req, sizeof(req)) != PUDN_PLAYER_OK || memcmp(req, PEER_MAGIC, 4u) != 0) {
    close(cfd);
    return PUDN_PLAYER_ERR_NET;
  }

  pudn_stream_stats st;
  (void)pudn_stream_get_stats(ctx, &st);

  /* Locate requested block digest */
  int found = 0;
  uint32_t found_idx = 0u;
  char hex[65];
  for (uint32_t i = 0u; i < st.block_count; ++i) {
    if (pudn_stream_block_digest_hex(ctx, i, hex) == PUDN_PLAYER_OK
        && memcmp(hex, req + 4u, 64u) == 0) {
      found = 1;
      found_idx = i;
      break;
    }
  }

  uint8_t hdr[4] = {0, 0, 0, 0};
  if (!found) {
    (void)send_all(cfd, hdr, 4u);
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  uint8_t *blk = (uint8_t *)malloc(st.block_size);
  if (blk == NULL) {
    close(cfd);
    return PUDN_PLAYER_ERR_OOM;
  }
  size_t got = 0u;
  uint64_t off = (uint64_t)found_idx * (uint64_t)st.block_size;
  if (pudn_stream_read_range(ctx, off, st.block_size, blk, &got) != PUDN_PLAYER_OK) {
    free(blk);
    (void)send_all(cfd, hdr, 4u);
    close(cfd);
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  hdr[0] = (uint8_t)((got >> 24u) & 0xFFu);
  hdr[1] = (uint8_t)((got >> 16u) & 0xFFu);
  hdr[2] = (uint8_t)((got >> 8u) & 0xFFu);
  hdr[3] = (uint8_t)(got & 0xFFu);
  int rc = send_all(cfd, hdr, 4u);
  if (rc == PUDN_PLAYER_OK) {
    rc = send_all(cfd, blk, got);
  }
  free(blk);
  close(cfd);
  return rc;
}

/*
 * NAME
 *      pudn_peer_fetch_block - fetch and SHA-256 verify one block from a peer
 *
 * SYNOPSIS
 *      int32_t pudn_peer_fetch_block(const char *host, uint16_t port,
 *                                    const char digest_hex[65],
 *                                    uint8_t *out_buf, size_t max_len,
 *                                    size_t *out_len);
 *
 * DESCRIPTION
 *      Connects over TCP to host:port, transmits "PUDN" + digest_hex, receives
 *      the length-prefixed block payload, and verifies its SHA-256 digest via
 *      libpudn_accel before returning PUDN_PLAYER_OK.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on verified receipt, PUDN_PLAYER_ERR_INTEGRITY
 *      on digest mismatch, or PUDN_PLAYER_ERR_NET / ERR_ARG.
 */
int32_t pudn_peer_fetch_block(
  const char *host,
  uint16_t port,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
  if (host == NULL || digest_hex == NULL || out_buf == NULL || out_len == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  set_peer_socket_timeouts(fd);

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host, &addr.sin_addr) != 1
      || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }

  uint8_t req[PEER_REQ_BYTES];
  memcpy(req, PEER_MAGIC, 4u);
  memcpy(req + 4u, digest_hex, 64u);
  if (send_all(fd, req, sizeof(req)) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }

  uint8_t hdr[4];
  if (recv_all(fd, hdr, 4u) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  size_t blen = ((size_t)hdr[0] << 24u) | ((size_t)hdr[1] << 16u) | ((size_t)hdr[2] << 8u) | (size_t)hdr[3];
  if (blen == 0u || blen > max_len) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  if (recv_all(fd, out_buf, blen) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  close(fd);

  /* Verify received payload against expected SHA-256 digest via thread-safe helper */
  char actual[65];
  if (pudn_secure_sha256_hex(out_buf, blen, actual) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  if (memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  *out_len = blen;
  return PUDN_PLAYER_OK;
}

static int is_lower_hex64(const char *s, size_t len) {
  if (s == NULL || len != 64u) {
    return 0;
  }
  for (size_t i = 0u; i < 64u; ++i) {
    char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return 0;
    }
  }
  return 1;
}

static int ct_equal_64(const char a[65], const char b[65]) {
  unsigned char diff = 0u;
  for (size_t i = 0u; i < 64u; ++i) {
    diff |= (unsigned char)(a[i] ^ b[i]);
  }
  return diff == 0u;
}

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void percent_decode_into(const char *src, size_t len, char *dst, size_t cap) {
  size_t w = 0u;
  for (size_t i = 0u; i < len && w + 1u < cap; ++i) {
    if (src[i] == '%' && i + 2u < len) {
      int hi = hex_nibble(src[i + 1u]);
      int lo = hex_nibble(src[i + 2u]);
      if (hi >= 0 && lo >= 0) {
        dst[w++] = (char)((hi << 4) | lo);
        i += 2u;
        continue;
      }
    }
    dst[w++] = src[i];
  }
  dst[w] = '\0';
}

static int is_valid_peer_endpoint(const char *hp) {
  if (hp == NULL || hp[0] == '\0' || hp[0] == ':') {
    return 0;
  }
  const char *colon = strrchr(hp, ':');
  if (colon == NULL || colon == hp || colon[1] == '\0') {
    return 0;
  }
  /* Reject whitespace, slashes, or control characters in host portion */
  for (const char *c = hp; c < colon; ++c) {
    unsigned char uc = (unsigned char)*c;
    if (uc <= 0x20u || uc >= 0x7Fu || uc == '/' || uc == '\\') {
      return 0;
    }
  }
  long port = 0;
  for (const char *p = colon + 1; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') {
      return 0;
    }
    port = port * 10L + (long)(*p - '0');
    if (port > 65535L) {
      return 0;
    }
  }
  return port >= 1L && port <= 65535L;
}

/*
 * NAME
 *      pudn_uri_parse - parse and validate a pudn://v1/ share link
 *
 * SYNOPSIS
 *      int32_t pudn_uri_parse(const char *uri, pudn_parsed_uri *out);
 *
 * DESCRIPTION
 *      Extracts the objectId, mandatory 64-char lowercase hex Merkle root
 *      (?root=...), and optional &peer=host:port bootstrap hints (up to
 *      PUDN_URI_MAX_PEERS). Rejects malformed schemes, missing/non-hex roots,
 *      or mismatched objectId root suffixes.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_uri_parse(const char *uri, pudn_parsed_uri *out) {
  static const char PREFIX[] = "pudn://v1/";
  if (uri == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memset(out, 0, sizeof(*out));
  if (strncmp(uri, PREFIX, sizeof(PREFIX) - 1u) != 0) {
    return PUDN_PLAYER_ERR_ARG;
  }
  const char *id_start = uri + (sizeof(PREFIX) - 1u);
  const char *qmark = strchr(id_start, '?');
  if (qmark == NULL || qmark == id_start) {
    return PUDN_PLAYER_ERR_ARG;
  }
  size_t id_len = (size_t)(qmark - id_start);
  if (id_len >= sizeof(out->object_id)) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memcpy(out->object_id, id_start, id_len);
  out->object_id[id_len] = '\0';

  const char *p = qmark + 1;
  while (*p != '\0') {
    const char *amp = strchr(p, '&');
    size_t tok_len = (amp != NULL) ? (size_t)(amp - p) : strlen(p);
    if (tok_len > 5u && strncmp(p, "root=", 5u) == 0) {
      const char *val = p + 5u;
      size_t vlen = tok_len - 5u;
      if (!is_lower_hex64(val, vlen)) {
        return PUDN_PLAYER_ERR_ARG;
      }
      memcpy(out->root_hex, val, 64u);
      out->root_hex[64] = '\0';
    } else if (tok_len > 5u && strncmp(p, "peer=", 5u) == 0 && out->peer_count < PUDN_URI_MAX_PEERS) {
      char decoded[96];
      percent_decode_into(p + 5u, tok_len - 5u, decoded, sizeof(decoded));
      if (is_valid_peer_endpoint(decoded)) {
        snprintf(out->peers[out->peer_count++], 96u, "%s", decoded);
      }
    }
    if (amp == NULL) {
      break;
    }
    p = amp + 1;
  }

  if (!is_lower_hex64(out->root_hex, 64u)) {
    return PUDN_PLAYER_ERR_ARG;
  }
  /* Require objectId root binding when formatted as pudn:obj:v1:sha256-v1:<hex> */
  static const char OBJ_PREFIX[] = "pudn:obj:v1:sha256-v1:";
  if (strncmp(out->object_id, OBJ_PREFIX, sizeof(OBJ_PREFIX) - 1u) == 0) {
    const char *suffix = out->object_id + (sizeof(OBJ_PREFIX) - 1u);
    if (!is_lower_hex64(suffix, strlen(suffix)) || !ct_equal_64(suffix, out->root_hex)) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
  }
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_verify_descriptor_root - zero-trust Merkle root check for a .pudn JSON
 *
 * SYNOPSIS
 *      int32_t pudn_verify_descriptor_root(const char *json, size_t json_len,
 *                                          const char expected_root[65]);
 *
 * DESCRIPTION
 *      Validates blockCount, extracts every block's 64-hex digestHex, recomputes
 *      the canonical domain-separated Merkle root through libpudn_accel, and
 *      verifies constant-time equality with expected_root from the pudn:// URI.
 *      Defeats malicious descriptor-swap and block-hash substitution attacks.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on exact cryptographic match, or an error code.
 */
int32_t pudn_verify_descriptor_root(const char *json, size_t json_len, const char expected_root[65]) {
  if (json == NULL || json_len == 0u || json_len > PUDN_MAX_DESC_BYTES ||
      !is_lower_hex64(expected_root, 64u)) {
    return PUDN_PLAYER_ERR_ARG;
  }
  const char *bc_key = strstr(json, "\"blockCount\"");
  if (bc_key == NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  const char *colon = strchr(bc_key + 12, ':');
  if (colon == NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  const char *bp = colon + 1;
  while (*bp == ' ' || *bp == '\t' || *bp == '\n' || *bp == '\r') {
    ++bp;
  }
  if (*bp < '0' || *bp > '9') {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  unsigned long long bc_u64 = strtoull(bp, NULL, 10);
  if (bc_u64 == 0u || bc_u64 > PUDN_PLAYER_MAX_BLOCKS) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  uint32_t block_count = (uint32_t)bc_u64;

  /* Validate totalSize and blockSize arithmetic consistency when present */
  const char *bs_key = strstr(json, "\"blockSize\"");
  const char *ts_key = strstr(json, "\"totalSize\"");
  if (bs_key != NULL && ts_key != NULL) {
    const char *bs_c = strchr(bs_key + 11, ':');
    const char *ts_c = strchr(ts_key + 11, ':');
    if (bs_c != NULL && ts_c != NULL) {
      unsigned long long bsz = strtoull(bs_c + 1, NULL, 10);
      unsigned long long tsz = strtoull(ts_c + 1, NULL, 10);
      if (bsz == 0u || bsz > (16ULL * 1024ULL * 1024ULL)) {
        return PUDN_PLAYER_ERR_INTEGRITY;
      }
      if (tsz > 0u) {
        if (bc_u64 > (UINT64_MAX / bsz)) {
          return PUDN_PLAYER_ERR_INTEGRITY;
        }
        uint64_t max_total = (uint64_t)bc_u64 * (uint64_t)bsz;
        uint64_t min_total = (uint64_t)(bc_u64 - 1u) * (uint64_t)bsz + 1u;
        if (tsz > max_total || tsz < min_total) {
          return PUDN_PLAYER_ERR_INTEGRITY;
        }
      }
    }
  }

  /* Verify claimed merkleRoot field matches expected_root */
  const char *mr_key = strstr(json, "\"merkleRoot\"");
  if (mr_key == NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  const char *mr_colon = strchr(mr_key + 12, ':');
  const char *mr_q1 = (mr_colon != NULL) ? strchr(mr_colon + 1, '"') : NULL;
  const char *mr_q2 = (mr_q1 != NULL) ? strchr(mr_q1 + 1, '"') : NULL;
  if (mr_q1 == NULL || mr_q2 == NULL || (size_t)(mr_q2 - (mr_q1 + 1)) != 64u) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  char claimed_root[65];
  memcpy(claimed_root, mr_q1 + 1, 64u);
  claimed_root[64] = '\0';
  if (!is_lower_hex64(claimed_root, 64u) || !ct_equal_64(claimed_root, expected_root)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  /* Collect all leaf digests and cryptographically recompute the Merkle root */
  const char *arr = strstr(json, "\"blocks\"");
  if (arr == NULL) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  char *leaves = (char *)malloc((size_t)block_count * 64u);
  if (leaves == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  const char *cur = arr;
  for (uint32_t i = 0u; i < block_count; ++i) {
    const char *dk = strstr(cur, "\"digestHex\"");
    const char *dc = (dk != NULL) ? strchr(dk + 11, ':') : NULL;
    const char *q1 = (dc != NULL) ? strchr(dc + 1, '"') : NULL;
    const char *q2 = (q1 != NULL) ? strchr(q1 + 1, '"') : NULL;
    if (q1 == NULL || q2 == NULL || !is_lower_hex64(q1 + 1, (size_t)(q2 - (q1 + 1)))) {
      free(leaves);
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
    memcpy(leaves + (size_t)i * 64u, q1 + 1, 64u);
    cur = q2 + 1;
  }

  char computed_root[65];
  int32_t mrc = pudn_secure_merkle_root_hex(leaves, block_count, computed_root);
  free(leaves);
  if (mrc != PUDN_PLAYER_OK || !ct_equal_64(computed_root, expected_root)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  return PUDN_PLAYER_OK;
}
