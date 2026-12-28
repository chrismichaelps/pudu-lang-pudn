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
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_player.h"

#define STUN_REQ_MAGIC "PBND"
#define STUN_RES_MAGIC "PMAP"
#define RELAY_MAGIC "PRLY"
#define RELAY_JOIN_BYTES 36u /* 4B magic + 32B session id */
#define RELAY_SPLICE_BUF 16384u

/*
 * NAME
 *      pudn_stun_listen - bind a UDP socket for WAN NAT reflexive probing
 *
 * SYNOPSIS
 *      int32_t pudn_stun_listen(uint16_t port, uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Creates an IPv4 UDP listener on loopback (or ephemeral port when 0)
 *      that responds to PBND probes with the sender's observed IPv4 and port.
 *
 * RETURN VALUE
 *      Returns socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_stun_listen(uint16_t port, uint16_t *bound_port) {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
  addr.sin_port = htons(port);
  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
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
 *      pudn_stun_serve_once - reply to one UDP reflexive binding probe
 *
 * SYNOPSIS
 *      int32_t pudn_stun_serve_once(int32_t udp_fd);
 *
 * DESCRIPTION
 *      Receives an 8-byte PBND packet and replies with a 14-byte PMAP packet
 *      containing the client's observed network-order IPv4 address and port.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_stun_serve_once(int32_t udp_fd) {
  if (udp_fd < 0) {
    return PUDN_PLAYER_ERR_ARG;
  }
  uint8_t req[8];
  struct sockaddr_in src;
  socklen_t slen = sizeof(src);
  ssize_t n = recvfrom(udp_fd, req, sizeof(req), 0, (struct sockaddr *)&src, &slen);
  if (n != 8 || memcmp(req, STUN_REQ_MAGIC, 4u) != 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  uint8_t rep[14];
  memcpy(rep, STUN_RES_MAGIC, 4u);
  memcpy(rep + 4, req + 4, 4u);
  memcpy(rep + 8, &src.sin_addr.s_addr, 4u);
  memcpy(rep + 12, &src.sin_port, 2u);
  ssize_t sent = sendto(udp_fd, rep, sizeof(rep), 0, (struct sockaddr *)&src, slen);
  return sent == 14 ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_NET;
}

/*
 * NAME
 *      pudn_stun_probe - discover this peer's reflexive UDP address
 *
 * SYNOPSIS
 *      int32_t pudn_stun_probe(const char *server_host, uint16_t server_port,
 *                              char out_reflexive_ip[64],
 *                              uint16_t *out_reflexive_port);
 *
 * DESCRIPTION
 *      Sends a PBND probe to server_host:server_port and parses the returned
 *      PMAP packet to populate out_reflexive_ip and out_reflexive_port.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_stun_probe(
  const char *server_host,
  uint16_t server_port,
  char out_reflexive_ip[64],
  uint16_t *out_reflexive_port
) {
  if (server_host == NULL || out_reflexive_ip == NULL || out_reflexive_port == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  struct sockaddr_in dst;
  memset(&dst, 0, sizeof(dst));
  dst.sin_family = AF_INET;
  dst.sin_port = htons(server_port);
  if (inet_pton(AF_INET, server_host, &dst.sin_addr) != 1) {
    close(fd);
    return PUDN_PLAYER_ERR_ARG;
  }
  uint8_t req[8] = { 'P', 'B', 'N', 'D', 0x12u, 0x34u, 0x56u, 0x78u };
  if (sendto(fd, req, sizeof(req), 0, (struct sockaddr *)&dst, sizeof(dst)) != 8) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  uint8_t rep[14];
  ssize_t n = recvfrom(fd, rep, sizeof(rep), 0, NULL, NULL);
  close(fd);
  if (n != 14 || memcmp(rep, STUN_RES_MAGIC, 4u) != 0 || memcmp(rep + 4, req + 4, 4u) != 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  struct in_addr ip;
  uint16_t port_be = 0u;
  memcpy(&ip.s_addr, rep + 8, 4u);
  memcpy(&port_be, rep + 12, 2u);
  const char *ip_str = inet_ntoa(ip);
  snprintf(out_reflexive_ip, 64u, "%s", ip_str != NULL ? ip_str : PUDN_PLAYER_LOOPBACK_HOST);
  *out_reflexive_port = ntohs(port_be);
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_relay_listen - bind a TCP listener for stateless circuit relaying
 *
 * SYNOPSIS
 *      int32_t pudn_relay_listen(uint16_t port, uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Binds a TCP socket that pairs two outbound peer connections sharing
 *      a 32-byte session identifier and forwards their E2E encrypted bytes.
 *
 * RETURN VALUE
 *      Returns listening fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_relay_listen(uint16_t port, uint16_t *bound_port) {
  return pudn_peer_listen(port, bound_port);
}

static int recv_fixed(int fd, uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n = recv(fd, buf + off, len - off, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    off += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

static int send_fixed(int fd, const uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    off += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_relay_serve_pair - splice two NAT-traversal peers by session ID
 *
 * SYNOPSIS
 *      int32_t pudn_relay_serve_pair(int32_t listen_fd);
 *
 * DESCRIPTION
 *      Accepts two peers presenting matching PRLY session IDs, confirms both
 *      with "OK", and forwards bytes bidirectionally via select() without
 *      inspecting or decrypting the end-to-end AEAD traffic.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK after both peers close, or an error code.
 */
int32_t pudn_relay_serve_pair(int32_t listen_fd) {
  if (listen_fd < 0) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int fa = accept(listen_fd, NULL, NULL);
  if (fa < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  uint8_t ja[RELAY_JOIN_BYTES];
  if (recv_fixed(fa, ja, sizeof(ja)) != PUDN_PLAYER_OK || memcmp(ja, RELAY_MAGIC, 4u) != 0) {
    close(fa);
    return PUDN_PLAYER_ERR_NET;
  }
  int fb = accept(listen_fd, NULL, NULL);
  if (fb < 0) {
    close(fa);
    return PUDN_PLAYER_ERR_NET;
  }
  uint8_t jb[RELAY_JOIN_BYTES];
  if (recv_fixed(fb, jb, sizeof(jb)) != PUDN_PLAYER_OK || memcmp(jb, RELAY_MAGIC, 4u) != 0 ||
      memcmp(ja + 4, jb + 4, 32u) != 0) {
    close(fa);
    close(fb);
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  const uint8_t ok[2] = { 'O', 'K' };
  (void)send_fixed(fa, ok, 2u);
  (void)send_fixed(fb, ok, 2u);

  uint8_t buf[RELAY_SPLICE_BUF];
  for (;;) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fa, &rfds);
    FD_SET(fb, &rfds);
    int maxfd = fa > fb ? fa : fb;
    if (select(maxfd + 1, &rfds, NULL, NULL, NULL) <= 0) {
      break;
    }
    if (FD_ISSET(fa, &rfds)) {
      ssize_t n = recv(fa, buf, sizeof(buf), 0);
      if (n <= 0 || send_fixed(fb, buf, (size_t)n) != PUDN_PLAYER_OK) {
        break;
      }
    }
    if (FD_ISSET(fb, &rfds)) {
      ssize_t n = recv(fb, buf, sizeof(buf), 0);
      if (n <= 0 || send_fixed(fa, buf, (size_t)n) != PUDN_PLAYER_OK) {
        break;
      }
    }
  }
  close(fa);
  close(fb);
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_relay_connect - join a stateless circuit relay session
 *
 * SYNOPSIS
 *      int32_t pudn_relay_connect(const char *relay_host, uint16_t relay_port,
 *                                 const char session_id[32]);
 *
 * DESCRIPTION
 *      Connects outbound to relay_host:relay_port, sends the 32-byte
 *      session_id, and waits for the relay's "OK" confirmation before
 *      returning the spliced socket descriptor ready for an X25519 handshake.
 *
 * RETURN VALUE
 *      Returns connected socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_relay_connect(const char *relay_host, uint16_t relay_port, const char session_id[32]) {
  if (relay_host == NULL || session_id == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  struct sockaddr_in dst;
  memset(&dst, 0, sizeof(dst));
  dst.sin_family = AF_INET;
  dst.sin_port = htons(relay_port);
  if (inet_pton(AF_INET, relay_host, &dst.sin_addr) != 1 ||
      connect(fd, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  uint8_t join[RELAY_JOIN_BYTES];
  memcpy(join, RELAY_MAGIC, 4u);
  memcpy(join + 4, session_id, 32u);
  uint8_t ack[2];
  if (send_fixed(fd, join, sizeof(join)) != PUDN_PLAYER_OK ||
      recv_fixed(fd, ack, 2u) != PUDN_PLAYER_OK ||
      ack[0] != 'O' || ack[1] != 'K') {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  return (int32_t)fd;
}
