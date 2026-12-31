/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Two threads stand between the caller and the network: one opens and closes
 * the frames, the other the TLS records. Each owns the sockets it reads, so
 * closing either end takes the whole tunnel down.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "pudn_player.h"
#include "pudn_sdk.h"
#include "tls.h"
#include "tunnel.h"
#include "websocket.h"

#define TUNNEL_PORT 443u
#define TUNNEL_OPEN_MS 10000u
#define TUNNEL_TICK_US 100000
#define TUNNEL_BUFFER (256 * 1024)

/* One thread's work: what it reads on the far side, and the near socket it serves */
typedef struct {
  sdk_tls *tls;                     /* NULL when far carries frames */
  int far;
  int near;
} section;

int sdk_tunnel_leads_to(const pudn_endpoint *ep) {
  uint8_t ip[16];

  return ep->port == TUNNEL_PORT && inet_pton(AF_INET, ep->host, ip) != 1 && inet_pton(AF_INET6, ep->host, ip) != 1;
}

static void close_section(const section *s) {
  sdk_tls_close(s->tls);
  close(s->far);
  close(s->near);
}

static void *section_main(void *arg) {
  section s = *(section *)arg;
  sigset_t pipe;

  free(arg);
  sigemptyset(&pipe);
  sigaddset(&pipe, SIGPIPE);
  (void)pthread_sigmask(SIG_BLOCK, &pipe, NULL);

  if (s.tls != NULL) {
    sdk_tls_carry(s.tls, s.near);
  } else {
    sdk_websocket_carry(s.far, WS_CLIENT, s.near);
  }

  close_section(&s);

  return NULL;
}

/* Put a thread in front of far; takes tls and far, and returns the socket to use instead */
static int32_t extend(sdk_tls *tls, int far) {
  int pair[2] = { -1, -1 };
  pthread_t thread;
  section *s = (section *)malloc(sizeof(*s));

  if (s == NULL || socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
    free(s);
    sdk_tls_close(tls);
    close(far);

    return PUDN_SDK_ERR_OOM;
  }

  *s = (section){ tls, far, pair[1] };

  for (size_t i = 0u; i < 2u; ++i) {
    int room = TUNNEL_BUFFER;

    (void)setsockopt(pair[i], SOL_SOCKET, SO_SNDBUF, &room, sizeof(room));
    (void)setsockopt(pair[i], SOL_SOCKET, SO_RCVBUF, &room, sizeof(room));
    pudn_net_no_sigpipe(pair[i]);
  }

  if (pthread_create(&thread, NULL, section_main, s) != 0) {
    close_section(s);
    close(pair[0]);
    free(s);

    return PUDN_SDK_ERR_OOM;
  }

  pthread_detach(thread);

  return pair[0];
}

int32_t sdk_tunnel_open(const pudn_endpoint *ep, int public_only) {
  int32_t fd = (public_only ? pudn_net_connect_public : pudn_net_connect)(ep->host, ep->port, PUDN_NET_CONNECT_TIMEOUT_MS);
  struct timeval tick = { 0, TUNNEL_TICK_US };
  struct timeval wait = { TUNNEL_OPEN_MS / 1000u, 0 };
  sdk_tls *tls = NULL;
  int now = 1;

  if (fd < 0) {
    return PUDN_SDK_ERR_NET;
  }

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof(tick));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &now, sizeof(now));

  uint64_t before = pudn_net_shorten_deadline(TUNNEL_OPEN_MS);
  int32_t rc = sdk_tls_open(fd, ep->host, &tls);

  if (rc != PUDN_SDK_OK) {
    close(fd);
  } else {
    fd = extend(tls, fd);
    rc = fd < 0 ? fd : PUDN_SDK_OK;
  }

  if (rc == PUDN_SDK_OK) {
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    rc = sdk_websocket_open(fd, ep->host);

    if (rc != PUDN_SDK_OK) {
      close(fd);
    }
  }

  pudn_net_restore_deadline(before);

  if (rc == PUDN_SDK_OK) {
    struct timeval none = { 0, 0 };

    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));

    return extend(NULL, fd);
  }

  return rc;
}
