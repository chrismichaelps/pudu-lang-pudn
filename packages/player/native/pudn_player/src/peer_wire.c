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
#include "pudn_net.h"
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
  pudn_net_no_sigpipe(cfd);

  uint8_t req[PEER_REQ_BYTES];

  if (pudn_net_recv_all(cfd, req, sizeof(req)) != PUDN_PLAYER_OK || memcmp(req, PEER_MAGIC, 4u) != 0) {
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
    (void)pudn_net_send_all(cfd, hdr, 4u);
    close(cfd);

    return PUDN_PLAYER_OK;
  }

  uint64_t off = 0u;
  uint32_t want = 0u;

  (void)pudn_stream_block_span(ctx, found_idx, &off, &want);

  uint8_t *blk = (uint8_t *)malloc(want > 0u ? want : 1u);

  if (blk == NULL) {
    close(cfd);

    return PUDN_PLAYER_ERR_OOM;
  }

  size_t got = 0u;

  if (pudn_stream_read_range(ctx, off, want, blk, &got) != PUDN_PLAYER_OK) {
    free(blk);
    (void)pudn_net_send_all(cfd, hdr, 4u);
    close(cfd);

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  hdr[0] = (uint8_t)((got >> 24u) & 0xFFu);
  hdr[1] = (uint8_t)((got >> 16u) & 0xFFu);
  hdr[2] = (uint8_t)((got >> 8u) & 0xFFu);
  hdr[3] = (uint8_t)(got & 0xFFu);

  int rc = pudn_net_send_all(cfd, hdr, 4u);

  if (rc == PUDN_PLAYER_OK) {
    rc = pudn_net_send_all(cfd, blk, got);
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

  int fd = pudn_net_connect(host, port, PUDN_NET_CONNECT_TIMEOUT_MS);

  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  set_peer_socket_timeouts(fd);

  uint8_t req[PEER_REQ_BYTES];

  memcpy(req, PEER_MAGIC, 4u);
  memcpy(req + 4u, digest_hex, 64u);

  if (pudn_net_send_all(fd, req, sizeof(req)) != PUDN_PLAYER_OK) {
    close(fd);

    return PUDN_PLAYER_ERR_NET;
  }

  uint8_t hdr[4];

  if (pudn_net_recv_all(fd, hdr, 4u) != PUDN_PLAYER_OK) {
    close(fd);

    return PUDN_PLAYER_ERR_NET;
  }

  size_t blen = ((size_t)hdr[0] << 24u) | ((size_t)hdr[1] << 16u) | ((size_t)hdr[2] << 8u) | (size_t)hdr[3];

  if (blen == 0u || blen > max_len) {
    close(fd);

    return PUDN_PLAYER_ERR_NET;
  }

  if (pudn_net_recv_all(fd, out_buf, blen) != PUDN_PLAYER_OK) {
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
