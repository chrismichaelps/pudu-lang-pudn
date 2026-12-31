/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Sockets on this computer, with a deadline on everything.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "platform.h"

#define WAIT_SLICE 100000u /* Between two looks at whether somebody wants to stop */

static struct sockaddr_in here(uint16_t port) {
  struct sockaddr_in a;

  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  return a;
}

static int prepared(int fd) {
  if (fd >= 0) {
    int on = 1;

    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    (void)fcntl(fd, F_SETFL, O_NONBLOCK);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
#ifdef SO_NOSIGPIPE
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  }

  return fd;
}

/* 1 when ready, 0 when it is too late or the laboratory stops */
static int ready(int fd, short events, uint64_t deadline) {
  for (;;) {
    uint64_t now = lab_now_us();
    struct pollfd p = { fd, events, 0 };
    uint64_t left = now < deadline ? deadline - now : 0u;
    int n = poll(&p, 1u, (int)((left < WAIT_SLICE ? left : WAIT_SLICE) / 1000u + (left > 0u)));

    if (n > 0) {
      return 1;
    }

    if ((n < 0 && errno != EINTR) || left == 0u || platform_cancelled()) {
      return 0;
    }
  }
}

static int bound_to(int fd, uint16_t port, uint16_t *bound) {
  struct sockaddr_in a = here(port);
  socklen_t len = sizeof(a);

  if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || getsockname(fd, (struct sockaddr *)&a, &len) != 0) {
    net_close(fd);

    return -1;
  }

  if (bound != NULL) {
    *bound = ntohs(a.sin_port);
  }

  return fd;
}

int net_listen(uint16_t port, uint16_t *bound) {
  int fd = prepared(socket(AF_INET, SOCK_STREAM, 0));
  int on = 1;

  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  fd = bound_to(fd, port, bound);

  if (fd >= 0 && listen(fd, 256) != 0) {
    net_close(fd);

    return -1;
  }

  return fd;
}

int net_accept(int listener, uint64_t deadline) {
  return ready(listener, POLLIN, deadline) ? prepared(accept(listener, NULL, NULL)) : -1;
}

int net_connect(uint16_t port, uint64_t deadline) {
  struct sockaddr_in a = here(port);
  int fd = prepared(socket(AF_INET, SOCK_STREAM, 0));

  if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
    int error = errno;
    socklen_t len = sizeof(error);

    if (error != EINPROGRESS || !ready(fd, POLLOUT, deadline) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error != 0) {
      net_close(fd);

      return -1;
    }
  }

  return fd;
}

long net_read_some(int fd, void *out, size_t len, uint64_t deadline) {
  for (;;) {
    ssize_t n = recv(fd, out, len, 0);

    if (n >= 0) {
      return (long)n;
    }

    if (errno != EINTR && ((errno != EAGAIN && errno != EWOULDBLOCK) || !ready(fd, POLLIN, deadline))) {
      return -1;
    }
  }
}

int net_read(int fd, void *out, size_t len, uint64_t deadline) {
  uint8_t *at = (uint8_t *)out;

  while (len > 0u) {
    long n = net_read_some(fd, at, len, deadline);

    if (n <= 0) {
      return -1;
    }

    at += n;
    len -= (size_t)n;
  }

  return 0;
}

int net_write(int fd, const void *data, size_t len, uint64_t deadline) {
  const uint8_t *at = (const uint8_t *)data;
#ifdef MSG_NOSIGNAL
  const int flags = MSG_NOSIGNAL;
#else
  const int flags = 0;
#endif
  while (len > 0u) {
    ssize_t n = send(fd, at, len, flags);

    if (n < 0) {
      if (errno != EINTR && ((errno != EAGAIN && errno != EWOULDBLOCK) || !ready(fd, POLLOUT, deadline))) {
        return -1;
      }

      continue;
    }

    at += n;
    len -= (size_t)n;
  }

  return 0;
}

long net_write_some(int fd, const void *data, size_t len) {
#ifdef MSG_NOSIGNAL
  ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
#else
  ssize_t n = send(fd, data, len, 0);
#endif

  return n >= 0 ? (long)n : errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
}

void net_finish(int fd) { (void)shutdown(fd, SHUT_WR); }

void net_abort(int fd) { (void)shutdown(fd, SHUT_RDWR); }

int net_udp(uint16_t port, uint16_t *bound) { return bound_to(prepared(socket(AF_INET, SOCK_DGRAM, 0)), port, bound); }

int net_udp_send(int fd, uint16_t port, const void *data, size_t len) {
  struct sockaddr_in a = here(port);

  return sendto(fd, data, len, 0, (struct sockaddr *)&a, sizeof(a)) == (ssize_t)len ? 0 : -1;
}

long net_udp_read(int fd, void *out, size_t len, uint16_t *from, uint64_t deadline) {
  struct sockaddr_in a;
  socklen_t alen = sizeof(a);

  memset(&a, 0, sizeof(a));

  if (!ready(fd, POLLIN, deadline)) {
    return -1;
  }

  ssize_t n = recvfrom(fd, out, len, 0, (struct sockaddr *)&a, &alen);

  if (n >= 0 && from != NULL) {
    *from = ntohs(a.sin_port);
  }

  return (long)n;
}

void net_close(int fd) {
  if (fd >= 0) {
    (void)close(fd);
  }
}

uint16_t net_free_port(void) {
  uint16_t port = 0u;

  net_close(net_listen(0u, &port));

  return port;
}
