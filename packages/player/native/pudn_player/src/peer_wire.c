/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200112L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define PEER_MAGIC "PUDN"
#define PEER_REQ_BYTES 68u /* 4-byte magic + 64-byte hex block digest */
#define PEER_LOOPBACK_IPV4 0x7F000001u /* 127.0.0.1 in host byte order */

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
  int yes = 1;
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = allow_lan ? htonl(INADDR_ANY) : htonl(PEER_LOOPBACK_IPV4);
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

  /* Verify received payload against expected SHA-256 digest */
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)blen);
  if (sa == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  memcpy(sa, out_buf, blen);
  if (pudn_accel_sha256_stage_a((int32_t)blen) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  static const char HEX[17] = "0123456789abcdef";
  char actual[65];
  for (int i = 0; i < 32; ++i) {
    int32_t b = pudn_accel_output_byte(i);
    actual[i * 2] = HEX[(b >> 4) & 0x0F];
    actual[i * 2 + 1] = HEX[b & 0x0F];
  }
  actual[64] = '\0';
  if (memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  *out_len = blen;
  return PUDN_PLAYER_OK;
}
