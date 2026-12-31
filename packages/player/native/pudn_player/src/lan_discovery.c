/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "pudn_player.h"

#define LAN_ANNOUNCE_MAGIC "PUDN2"
#define LAN_TAG_LABEL "PUDN-LAN-V1|"
#define LAN_PACKET_MAX_BYTES 512u
#define SIGNAL_QUEUE_CAP 64u
#define SIGNAL_MSG_MAX_BYTES 4097u
#define SIGNAL_EXPIRY_SEC 60 /* An unread message must not hold its slot forever */

typedef struct {
  int occupied;
  time_t queued_at;
  char to_peer[64];
  char payload[SIGNAL_MSG_MAX_BYTES];
} signal_slot;

static signal_slot g_signal_queue[SIGNAL_QUEUE_CAP];
static pthread_mutex_t g_signal_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * NAME
 *      pudn_lan_open_listener - join the PUDN LAN UDP multicast discovery group
 *
 * SYNOPSIS
 *      int32_t pudn_lan_open_listener(uint16_t port);
 *
 * DESCRIPTION
 *      Opens an IPv4 UDP socket bound to port (defaults to PUDN_LAN_MCAST_PORT
 *      when port == 0) with SO_REUSEADDR and joins PUDN_LAN_MCAST_GROUP so
 *      local peers can discover one another without a central server.
 *
 * RETURN VALUE
 *      Returns socket file descriptor (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_lan_open_listener(uint16_t port) {
  if (port == 0u) {
    port = (uint16_t)PUDN_LAN_MCAST_PORT;
  }

  int fd = socket(AF_INET, SOCK_DGRAM, 0);

  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  int yes = 1;

  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_REUSEPORT
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes));
#endif

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);

  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);

    return PUDN_PLAYER_ERR_NET;
  }

  struct ip_mreq mreq;

  memset(&mreq, 0, sizeof(mreq));
  mreq.imr_multiaddr.s_addr = inet_addr(PUDN_LAN_MCAST_GROUP);
  mreq.imr_interface.s_addr = htonl(INADDR_ANY);

  if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
    mreq.imr_interface.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
    (void)setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
  }

  return (int32_t)fd;
}

/*
 * NAME
 *      pudn_lan_tag - name an object on the network without revealing it
 *
 * DESCRIPTION
 *      Hashes the object ID. Whoever holds the link recognizes the tag; anyone
 *      else learns nothing that would let them ask a peer for the object.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_lan_tag(const char *object_id, char out[65]) {
  char text[sizeof(LAN_TAG_LABEL) + 160u];

  if (object_id == NULL || strlen(object_id) >= 160u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  int len = snprintf(text, sizeof(text), "%s%s", LAN_TAG_LABEL, object_id);

  return pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, out);
}

/*
 * NAME
 *      pudn_lan_announce - broadcast a PUDN peer presence datagram on the LAN
 *
 * SYNOPSIS
 *      int32_t pudn_lan_announce(uint16_t mcast_port, const char *object_id,
 *                                uint16_t peer_port, uint16_t http_port);
 *
 * DESCRIPTION
 *      Sends a single UDP multicast announcement containing the active
 *      object_id, TCP peer block port, and HTTP 206 streaming port to
 *      PUDN_LAN_MCAST_GROUP so neighboring LAN nodes can discover this peer.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_lan_announce(
  uint16_t mcast_port,
  const char *object_id,
  uint16_t peer_port,
  uint16_t http_port
) {
  char tag[65];

  if (pudn_lan_tag(object_id, tag) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (mcast_port == 0u) {
    mcast_port = (uint16_t)PUDN_LAN_MCAST_PORT;
  }

  int fd = socket(AF_INET, SOCK_DGRAM, 0);

  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  unsigned char loop = 1u;
  unsigned char ttl = 1u;

  (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
  (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

  struct sockaddr_in dst;

  memset(&dst, 0, sizeof(dst));
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = inet_addr(PUDN_LAN_MCAST_GROUP);
  dst.sin_port = htons(mcast_port);

  char pkt[LAN_PACKET_MAX_BYTES];
  int plen = snprintf(
    pkt, sizeof(pkt), "%s %s %u %u",
    LAN_ANNOUNCE_MAGIC, tag, (unsigned)peer_port, (unsigned)http_port
  );
  ssize_t sent = sendto(fd, pkt, (size_t)plen, 0, (struct sockaddr *)&dst, sizeof(dst));

  if (sent != plen) {
    /* Fallback to loopback multicast interface when host has no active LAN route */
    struct in_addr lo;

    lo.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
    (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &lo, sizeof(lo));
    sent = sendto(fd, pkt, (size_t)plen, 0, (struct sockaddr *)&dst, sizeof(dst));
  }

  close(fd);

  return sent == plen ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_NET;
}

/*
 * NAME
 *      pudn_lan_discover_once - await one LAN multicast peer announcement
 *
 * SYNOPSIS
 *      int32_t pudn_lan_discover_once(int32_t mcast_fd, int32_t timeout_ms,
 *                                     pudn_lan_peer *out);
 *
 * DESCRIPTION
 *      Polls mcast_fd for up to timeout_ms milliseconds using select(),
 *      parses an incoming PUDN2 announcement packet, and populates out with
 *      the sender IPv4 address, TCP peer port, HTTP streaming port, and
 *      announced object's tag.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK when a valid peer announcement is received,
 *      or PUDN_PLAYER_ERR_NET on timeout or malformed packet.
 */
int32_t pudn_lan_discover_once(int32_t mcast_fd, int32_t timeout_ms, pudn_lan_peer *out) {
  if (mcast_fd < 0 || out == NULL || timeout_ms < 0) {
    return PUDN_PLAYER_ERR_ARG;
  }

  fd_set rfds;

  FD_ZERO(&rfds);
  FD_SET(mcast_fd, &rfds);

  struct timeval tv;

  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;

  if (select(mcast_fd + 1, &rfds, NULL, NULL, &tv) <= 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  char pkt[LAN_PACKET_MAX_BYTES];
  struct sockaddr_in src;
  socklen_t slen = sizeof(src);
  ssize_t n = recvfrom(mcast_fd, pkt, sizeof(pkt) - 1u, 0, (struct sockaddr *)&src, &slen);

  if (n <= 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  pkt[n] = '\0';

  char magic[16] = {0};
  char tag[65] = {0};
  unsigned pport = 0u;
  unsigned hport = 0u;

  if (sscanf(pkt, "%15s %64s %u %u", magic, tag, &pport, &hport) != 4 ||
      strcmp(magic, LAN_ANNOUNCE_MAGIC) != 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  memset(out, 0, sizeof(*out));

  const char *ip = inet_ntoa(src.sin_addr);

  snprintf(out->host, sizeof(out->host), "%s", ip != NULL ? ip : PUDN_PLAYER_LOOPBACK_HOST);
  out->peer_port = (uint16_t)pport;
  out->http_port = (uint16_t)hport;
  snprintf(out->tag, sizeof(out->tag), "%s", tag);

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_signal_enqueue - enqueue a WebRTC signaling message for a peer
 *
 * SYNOPSIS
 *      int32_t pudn_signal_enqueue(const char *to_peer, const char *payload_json);
 *
 * DESCRIPTION
 *      Stores an SDP offer, answer, or ICE candidate JSON message in the
 *      bounded in-memory signaling broker addressed to to_peer.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_OOM if full.
 */
int32_t pudn_signal_enqueue(const char *to_peer, const char *payload_json) {
  if (to_peer == NULL || payload_json == NULL || to_peer[0] == '\0' ||
      strlen(payload_json) >= SIGNAL_MSG_MAX_BYTES) {
    return PUDN_PLAYER_ERR_ARG;
  }

  time_t now = time(NULL);

  pthread_mutex_lock(&g_signal_lock);

  for (uint32_t i = 0; i < SIGNAL_QUEUE_CAP; ++i) {
    if (!g_signal_queue[i].occupied || now - g_signal_queue[i].queued_at > SIGNAL_EXPIRY_SEC) {
      g_signal_queue[i].occupied = 1;
      g_signal_queue[i].queued_at = now;
      snprintf(g_signal_queue[i].to_peer, sizeof(g_signal_queue[i].to_peer), "%s", to_peer);
      snprintf(g_signal_queue[i].payload, sizeof(g_signal_queue[i].payload), "%s", payload_json);
      pthread_mutex_unlock(&g_signal_lock);

      return PUDN_PLAYER_OK;
    }
  }

  pthread_mutex_unlock(&g_signal_lock);

  return PUDN_PLAYER_ERR_OOM;
}

/*
 * NAME
 *      pudn_signal_dequeue_json - drain queued signaling messages as a JSON array
 *
 * SYNOPSIS
 *      int32_t pudn_signal_dequeue_json(const char *for_peer, char *out_json,
 *                                       size_t max_out);
 *
 * DESCRIPTION
 *      Collects and removes all queued signaling payloads addressed to
 *      for_peer (or broadcast "*") into a JSON array string in out_json.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_signal_dequeue_json(const char *for_peer, char *out_json, size_t max_out) {
  if (for_peer == NULL || out_json == NULL || max_out < 4u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t w = 0u;

  out_json[w++] = '[';

  int first = 1;

  pthread_mutex_lock(&g_signal_lock);

  for (uint32_t i = 0; i < SIGNAL_QUEUE_CAP; ++i) {
    if (!g_signal_queue[i].occupied) {
      continue;
    }

    if (strcmp(g_signal_queue[i].to_peer, for_peer) != 0 &&
        strcmp(g_signal_queue[i].to_peer, "*") != 0) {
      continue;
    }

    size_t plen = strlen(g_signal_queue[i].payload);

    if (w + plen + 4u >= max_out) {
      break;
    }

    if (!first) {
      out_json[w++] = ',';
    }

    memcpy(out_json + w, g_signal_queue[i].payload, plen);
    w += plen;
    first = 0;
    g_signal_queue[i].occupied = 0;
  }

  pthread_mutex_unlock(&g_signal_lock);
  out_json[w++] = ']';
  out_json[w] = '\0';

  return PUDN_PLAYER_OK;
}
