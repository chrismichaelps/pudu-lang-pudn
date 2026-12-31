/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include "pudn_net.h"
#include "pudn_player.h"

#define NET_PACED_CHUNK_BYTES 16384u
#define NET_ANSWER_WAIT_MS 20000u
#define NET_SLOWEST_BYTES_PER_SEC 4096u /* A peer slower than this is as good as gone */
#define V4_MAPPED_PREFIX "::ffff:"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 /* Apple hosts use the SO_NOSIGPIPE socket option */
#endif

/*
 * NAME
 *      pudn_endpoint_parse - split "host:port" or "[ipv6]:port"
 *
 * SYNOPSIS
 *      int32_t pudn_endpoint_parse(const char *text, pudn_endpoint *out);
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK, or PUDN_PLAYER_ERR_ARG when the host is empty,
 *      contains anything but name or address characters, or the port is not
 *      within 1..65535.
 */
int32_t pudn_endpoint_parse(const char *text, pudn_endpoint *out) {
  if (text == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  const char *host = text;
  const char *colon = strrchr(text, ':');

  if (colon == NULL || colon == text) {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t len = (size_t)(colon - text);
  int bracketed = text[0] == '[';

  if (bracketed) {
    if (len < 3u || text[len - 1u] != ']') {
      return PUDN_PLAYER_ERR_ARG;
    }

    ++host;
    len -= 2u;
  }

  if (len >= sizeof(out->host) || (bracketed && memchr(host, ':', len) == NULL)) {
    return PUDN_PLAYER_ERR_ARG; /* Brackets hold an address with colons, and nothing else */
  }

  for (size_t i = 0u; i < len; ++i) {
    char c = host[i];
    int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';

    if (!ok && !(bracketed && (c == ':' || c == '%'))) {
      return PUDN_PLAYER_ERR_ARG;
    }
  }

  uint32_t port = 0u;
  const char *p = colon + 1;

  if (*p == '\0') {
    return PUDN_PLAYER_ERR_ARG;
  }

  for (; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9' || (port = port * 10u + (uint32_t)(*p - '0')) > 65535u) {
      return PUDN_PLAYER_ERR_ARG;
    }
  }

  if (port == 0u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memcpy(out->host, host, len);
  out->host[len] = '\0';
  out->port = (uint16_t)port;

  return PUDN_PLAYER_OK;
}

void pudn_endpoint_format(const pudn_endpoint *ep, char out[PUDN_NET_ENDPOINT_BYTES]) {
  int v6 = strchr(ep->host, ':') != NULL;

  snprintf(out, PUDN_NET_ENDPOINT_BYTES, "%s%s%s:%u", v6 ? "[" : "", ep->host, v6 ? "]" : "", (unsigned)ep->port);
}

void pudn_net_no_sigpipe(int32_t fd) {
#ifdef SO_NOSIGPIPE
  int one = 1;

  (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
  (void)fd;
#endif
}

static int connect_within(int fd, const struct sockaddr *addr, socklen_t len, int32_t timeout_ms) {
  int flags = fcntl(fd, F_GETFL, 0);

  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return 0;
  }

  if (connect(fd, addr, len) != 0) {
    struct pollfd pfd = { fd, POLLOUT, 0 };
    int err = 0;
    socklen_t elen = sizeof(err);

    if (errno != EINPROGRESS || poll(&pfd, 1u, timeout_ms) != 1 ||
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0) {
      return 0;
    }
  }

  return fcntl(fd, F_SETFL, flags) == 0;
}

static int is_on_our_net(const uint8_t ip[16]);
static int unwrap_v4(uint8_t ip[16]);

/*
 * Judges the address that is dialled, so a name cannot lead elsewhere between
 * two lookups. Public addresses on our own network are as close as private ones.
 */
static int is_public(const struct sockaddr *addr) {
  uint8_t ip[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };

  if (addr->sa_family == AF_INET) {
    memcpy(ip + 12, &((const struct sockaddr_in *)(const void *)addr)->sin_addr, 4u);
  } else if (addr->sa_family == AF_INET6) {
    memcpy(ip, &((const struct sockaddr_in6 *)(const void *)addr)->sin6_addr, 16u);
  } else {
    return 0;
  }

  return pudn_net_scope_of(ip) == PUDN_SCOPE_PUBLIC && !is_on_our_net(ip) && !(unwrap_v4(ip) && is_on_our_net(ip));
}

/*
 * NAME
 *      pudn_net_connect - open a TCP connection with a deadline
 *
 * SYNOPSIS
 *      int32_t pudn_net_connect(const char *host, uint16_t port,
 *                               int32_t timeout_ms);
 *
 * DESCRIPTION
 *      Resolves host as an IPv4 or IPv6 literal or a DNS name and tries each
 *      address in turn, giving every attempt timeout_ms.
 *
 * RETURN VALUE
 *      Returns a blocking socket, or PUDN_PLAYER_ERR_NET.
 */
static int32_t connect_to(const char *host, uint16_t port, int32_t timeout_ms, int public_only) {
  char service[8];
  struct addrinfo hints;
  struct addrinfo *list = NULL;

  if (host == NULL || port == 0u) {
    return PUDN_PLAYER_ERR_NET;
  }

  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  snprintf(service, sizeof(service), "%u", (unsigned)port);

  if (getaddrinfo(host, service, &hints, &list) != 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  int32_t found = PUDN_PLAYER_ERR_NET;

  for (const struct addrinfo *a = list; a != NULL && found < 0; a = a->ai_next) {
    int fd = public_only && !is_public(a->ai_addr) ? -1 : socket(a->ai_family, a->ai_socktype, a->ai_protocol);

    if (fd < 0) {
      continue;
    }

    pudn_net_no_sigpipe(fd);

    if (connect_within(fd, a->ai_addr, a->ai_addrlen, timeout_ms)) {
      found = fd;
    } else {
      close(fd);
    }
  }

  freeaddrinfo(list);

  return found;
}

int32_t pudn_net_connect(const char *host, uint16_t port, int32_t timeout_ms) {
  return connect_to(host, port, timeout_ms, 0);
}

int32_t pudn_net_connect_public(const char *host, uint16_t port, int32_t timeout_ms) {
  return connect_to(host, port, timeout_ms, 1);
}

/*
 * NAME
 *      pudn_net_listen_any - listen on every interface over IPv6 and IPv4
 *
 * SYNOPSIS
 *      int32_t pudn_net_listen_any(uint16_t port, uint16_t *bound_port);
 *
 * RETURN VALUE
 *      Returns a listening socket, or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_net_listen_any(uint16_t port, uint16_t *bound_port) {
  int fd = socket(AF_INET6, SOCK_STREAM, 0);

  if (fd < 0) {
    return pudn_peer_listen_addr(port, 1, bound_port); /* Host without IPv6 */
  }

  int off = 0;
  int on = 1;
  struct sockaddr_in6 addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin6_family = AF_INET6;
  addr.sin6_addr = in6addr_any;
  addr.sin6_port = htons(port);
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

  socklen_t len = sizeof(addr);

  if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off)) != 0 ||
      bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, SOMAXCONN) != 0 ||
      getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
    close(fd);

    return PUDN_PLAYER_ERR_NET;
  }

  if (bound_port != NULL) {
    *bound_port = ntohs(addr.sin6_port);
  }

  return fd;
}

/* The part after % only names an interface on this machine */
int32_t pudn_net_ip(const char *host, uint8_t ip[16]) {
  char text[PUDN_NET_HOST_BYTES];
  size_t len = host != NULL ? strcspn(host, "%") : 0u;

  if (len == 0u || len >= sizeof(text)) {
    return 0;
  }

  memcpy(text, host, len);
  text[len] = '\0';
  memset(ip, 0, 10u);
  memset(ip + 10, 0xFF, 2u);

  return inet_pton(AF_INET, text, ip + 12) == 1 || inet_pton(AF_INET6, text, ip) == 1;
}

/* Visit interface addresses; with want NULL the first LAN IPv4 address wins */
static int32_t find_interface(const uint8_t *want, char out[PUDN_NET_HOST_BYTES]) {
  struct ifaddrs *list = NULL;
  int32_t found = 0;
  uint8_t have[16];

  if (getifaddrs(&list) != 0) {
    return 0;
  }

  for (const struct ifaddrs *a = list; a != NULL && !found; a = a->ifa_next) {
    int family = a->ifa_addr != NULL ? a->ifa_addr->sa_family : AF_UNSPEC;
    socklen_t len = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    char text[PUDN_NET_HOST_BYTES];

    if ((family != AF_INET && family != AF_INET6) || (a->ifa_flags & IFF_UP) == 0u ||
        getnameinfo(a->ifa_addr, len, text, sizeof(text), NULL, 0, NI_NUMERICHOST) != 0) {
      continue;
    }

    if (want != NULL) {
      found = pudn_net_ip(text, have) && memcmp(want, have, sizeof(have)) == 0;
    } else if (family == AF_INET && (a->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) == 0u) {
      memcpy(out, text, sizeof(text));
      found = 1;
    }
  }

  freeifaddrs(list);

  return found;
}

/* The bytes of an address or a mask, and how many there are */
static size_t raw_bytes(const struct sockaddr *addr, const uint8_t **out) {
  if (addr->sa_family == AF_INET) {
    *out = (const uint8_t *)&((const struct sockaddr_in *)(const void *)addr)->sin_addr;

    return 4u;
  }

  *out = (const uint8_t *)&((const struct sockaddr_in6 *)(const void *)addr)->sin6_addr;

  return addr->sa_family == AF_INET6 ? 16u : 0u;
}

/* Some systems leave out the zeros that a mask ends with */
static size_t mask_bytes(const struct sockaddr *mask, size_t len) {
#ifdef __APPLE__
  size_t start = mask->sa_family == AF_INET ? offsetof(struct sockaddr_in, sin_addr) : offsetof(struct sockaddr_in6, sin6_addr);
  size_t held = mask->sa_len > start ? mask->sa_len - start : 0u;

  return held < len ? held : len;
#else
  (void)mask;

  return len;
#endif
}

/* Whether an address is ours, or reached without a router. An empty mask says nothing. */
static int is_on_our_net(const uint8_t ip[16]) {
  static const uint8_t MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
  struct ifaddrs *list = NULL;
  int is_four = memcmp(ip, MAPPED, sizeof(MAPPED)) == 0;
  int found = 0;

  if (getifaddrs(&list) != 0) {
    return 1; /* Nobody can tell, so nobody is dialled */
  }

  for (const struct ifaddrs *a = list; a != NULL && !found; a = a->ifa_next) {
    const uint8_t *have = NULL;
    const uint8_t *bits = NULL;
    uint8_t mask[16] = { 0 };

    if (a->ifa_addr == NULL || a->ifa_addr->sa_family != (is_four ? AF_INET : AF_INET6) || (a->ifa_flags & IFF_UP) == 0u) {
      continue;
    }

    size_t len = raw_bytes(a->ifa_addr, &have);
    const uint8_t *want = is_four ? ip + 12 : ip;

    found = memcmp(have, want, len) == 0;

    if (!found && a->ifa_netmask != NULL && a->ifa_netmask->sa_family == a->ifa_addr->sa_family) {
      int same = 1;

      (void)raw_bytes(a->ifa_netmask, &bits);
      memcpy(mask, bits, mask_bytes(a->ifa_netmask, len));

      for (size_t i = 0u; i < len; ++i) {
        same = same && (have[i] & mask[i]) == (want[i] & mask[i]);
      }

      found = same && mask[0] != 0u;
    }
  }

  freeifaddrs(list);

  return found;
}

/* Whether host is a numeric address of this machine, in any spelling */
int32_t pudn_net_is_local(const char *host) {
  uint8_t ip[16];

  return pudn_net_ip(host, ip) && find_interface(ip, NULL);
}

int32_t pudn_net_lan_address(char out[PUDN_NET_HOST_BYTES]) {
  return find_interface(NULL, out) ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_NET;
}

typedef struct {
  uint32_t network;
  uint32_t mask;
  pudn_net_scope scope;
} v4_range;

static const v4_range V4_RANGES[] = {
  { 0x00000000u, 0xFF000000u, PUDN_SCOPE_NONE }, { 0x7F000000u, 0xFF000000u, PUDN_SCOPE_MACHINE },
  { 0x0A000000u, 0xFF000000u, PUDN_SCOPE_PRIVATE }, { 0xAC100000u, 0xFFF00000u, PUDN_SCOPE_PRIVATE },
  { 0xC0A80000u, 0xFFFF0000u, PUDN_SCOPE_PRIVATE }, { 0xA9FE0000u, 0xFFFF0000u, PUDN_SCOPE_PRIVATE },
  { 0x64400000u, 0xFFC00000u, PUDN_SCOPE_PRIVATE }, { 0xE0000000u, 0xE0000000u, PUDN_SCOPE_NONE }
};

static int is_v4(const uint8_t ip[16]) {
  static const uint8_t MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };

  return memcmp(ip, MAPPED, sizeof(MAPPED)) == 0;
}

/* Turn a NAT64 or 6to4 address into the IPv4 address it leads to; 0 when it is neither */
static int unwrap_v4(uint8_t ip[16]) {
  static const struct { uint8_t start[12]; size_t bytes; } CARRIERS[] = { { { 0, 0x64, 0xFF, 0x9B }, 12u }, { { 0x20, 0x02 }, 2u } };

  for (size_t i = 0u; i < sizeof(CARRIERS) / sizeof(CARRIERS[0]); ++i) {
    if (memcmp(ip, CARRIERS[i].start, CARRIERS[i].bytes) == 0) {
      memmove(ip + 12, ip + CARRIERS[i].bytes, 4u);
      memset(ip, 0, 10u);
      memset(ip + 10, 0xFF, 2u);

      return 1;
    }
  }

  return 0;
}

pudn_net_scope pudn_net_scope_of(const uint8_t ip[16]) {
  static const uint8_t ONE[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
  static const uint8_t TEREDO[4] = { 0x20, 0x01, 0, 0 };

  if (is_v4(ip)) {
    uint32_t v4 = (uint32_t)ip[12] << 24 | (uint32_t)ip[13] << 16 | (uint32_t)ip[14] << 8 | ip[15];

    for (size_t i = 0u; i < sizeof(V4_RANGES) / sizeof(V4_RANGES[0]); ++i) {
      if ((v4 & V4_RANGES[i].mask) == V4_RANGES[i].network) {
        return V4_RANGES[i].scope;
      }
    }

    return PUDN_SCOPE_PUBLIC;
  }

  if (memcmp(ip, ONE, 16u) == 0) {
    return PUDN_SCOPE_MACHINE;
  }

  /* One that leads to a private address is no place at all: it neither earns trust nor is dialled */
  uint8_t inside[16];

  memcpy(inside, ip, sizeof(inside));

  if (unwrap_v4(inside)) {
    return pudn_net_scope_of(inside) == PUDN_SCOPE_PUBLIC ? PUDN_SCOPE_PUBLIC : PUDN_SCOPE_NONE;
  }

  if ((ip[0] & 0xFEu) == 0xFCu || (ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u)) {
    return PUDN_SCOPE_PRIVATE;
  }

  /* Only 2000::/3 is given out for public use, and Teredo inside it hides where it leads */
  return (ip[0] & 0xE0u) == 0x20u && memcmp(ip, TEREDO, sizeof(TEREDO)) != 0 ? PUDN_SCOPE_PUBLIC : PUDN_SCOPE_NONE;
}

/*
 * NAME
 *      pudn_net_may_share - whether one peer may tell another about an address
 *
 * DESCRIPTION
 *      Holds in both directions: a peer on the internet neither sends us to a
 *      private address nor learns one from us. Names are never shared, because
 *      they could lead anywhere by the time they are looked up.
 */
int32_t pudn_net_may_share(const char *with, const char *what) {
  uint8_t to[16], ip[16];

  if (what == NULL || strchr(what, '%') != NULL || !pudn_net_ip(with, to) || !pudn_net_ip(what, ip)) {
    return 0;
  }

  pudn_net_scope scope = pudn_net_scope_of(ip);

  return scope != PUDN_SCOPE_NONE && scope <= pudn_net_scope_of(to);
}

/* Whether to connect where a peer sends us; only this machine may name its own addresses */
int32_t pudn_net_may_dial(const char *told_by, const char *what) {
  uint8_t ip[16];

  if (!pudn_net_may_share(told_by, what) || !pudn_net_ip(what, ip)) {
    return 0;
  }

  return pudn_net_is_local(told_by) || (!find_interface(ip, NULL) && !(unwrap_v4(ip) && find_interface(ip, NULL)));
}

/* Numeric address of either end of a connected socket */
int32_t pudn_net_address(int32_t fd, int32_t remote, pudn_endpoint *out) {
  struct sockaddr_storage addr;
  socklen_t len = sizeof(addr);
  char service[8];
  int rc = remote ? getpeername(fd, (struct sockaddr *)&addr, &len) : getsockname(fd, (struct sockaddr *)&addr, &len);

  if (rc != 0 || getnameinfo((struct sockaddr *)&addr, len, out->host, sizeof(out->host), service, sizeof(service),
                             NI_NUMERICHOST | NI_NUMERICSERV) != 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  if (strncmp(out->host, V4_MAPPED_PREFIX, sizeof(V4_MAPPED_PREFIX) - 1u) == 0 && strchr(out->host, '.') != NULL) {
    memmove(out->host, out->host + sizeof(V4_MAPPED_PREFIX) - 1u, strlen(out->host + sizeof(V4_MAPPED_PREFIX) - 1u) + 1u);
  }

  unsigned port = 0u;

  (void)sscanf(service, "%u", &port);
  out->port = (uint16_t)port;

  return PUDN_PLAYER_OK;
}

static _Thread_local uint64_t t_until_ms = 0u;
static _Thread_local pudn_net_stop_fn t_stop = NULL;
static _Thread_local void *t_stop_user = NULL;

static uint64_t now_ms(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/*
 * NAME
 *      pudn_net_set_deadline - bound all receiving on this thread
 *
 * DESCRIPTION
 *      Checked before every read, so a peer that sends one byte at a time
 *      cannot outlast it. A single read is still bounded only by the socket's
 *      own timeout. A wait_ms of 0 removes the deadline.
 */
void pudn_net_set_deadline(uint32_t wait_ms, pudn_net_stop_fn stop, void *user) {
  t_until_ms = wait_ms > 0u ? now_ms() + wait_ms : 0u;
  t_stop = stop;
  t_stop_user = user;
}

int32_t pudn_net_is_expired(void) {
  return t_until_ms != 0u && (now_ms() > t_until_ms || (t_stop != NULL && t_stop(t_stop_user)));
}

/* How long an answer of this size may take from the slowest peer worth keeping */
uint32_t pudn_net_wait_ms(size_t bytes) {
  uint64_t wait = NET_ANSWER_WAIT_MS + (uint64_t)bytes * 1000u / NET_SLOWEST_BYTES_PER_SEC;

  return wait < UINT32_MAX ? (uint32_t)wait : UINT32_MAX;
}

uint64_t pudn_net_shorten_deadline(uint32_t wait_ms) {
  uint64_t before = t_until_ms;
  uint64_t until = now_ms() + wait_ms;

  t_until_ms = before != 0u && before < until ? before : until;

  return before;
}

void pudn_net_restore_deadline(uint64_t until_ms) {
  t_until_ms = until_ms;
}

static _Thread_local pudn_net_pacer_fn t_pacer = NULL;
static _Thread_local void *t_pacer_user = NULL;

void pudn_net_set_pacer(pudn_net_pacer_fn pacer, void *user) {
  t_pacer = pacer;
  t_pacer_user = user;
}

static size_t chunk_of(size_t len) {
  return t_pacer != NULL && len > NET_PACED_CHUNK_BYTES ? NET_PACED_CHUNK_BYTES : len;
}

/*
 * Our own speed limit is not the peer's fault, so waiting for it moves the
 * deadline, but only by the share of the chunk that really moved. Otherwise
 * each single byte of a slow peer would buy it a whole turn.
 */
static void pace(int32_t sending, size_t moved, size_t chunk) {
  if (t_pacer == NULL) {
    return;
  }

  uint64_t from = now_ms();

  t_pacer(t_pacer_user, sending, moved);

  if (t_until_ms != 0u) {
    t_until_ms += (now_ms() - from) * moved / chunk;
  }
}

int32_t pudn_net_send_all(int32_t fd, const void *buf, size_t len) {
  const uint8_t *p = (const uint8_t *)buf;

  while (len > 0u) {
    size_t take = chunk_of(len);

    pace(1, take, take);

    ssize_t n = send(fd, p, take, MSG_NOSIGNAL);

    if (n < 0 && errno == EINTR) {
      continue;
    }

    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }

    p += n;
    len -= (size_t)n;
  }

  return PUDN_PLAYER_OK;
}

int32_t pudn_net_recv_all(int32_t fd, void *buf, size_t len) {
  uint8_t *p = (uint8_t *)buf;

  while (len > 0u) {
    if (pudn_net_is_expired()) {
      return PUDN_PLAYER_ERR_NET;
    }

    size_t take = chunk_of(len);
    ssize_t n = recv(fd, p, take, 0);

    if (n < 0 && errno == EINTR) {
      continue;
    }

    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }

    pace(0, (size_t)n, take);
    p += n;
    len -= (size_t)n;
  }

  return PUDN_PLAYER_OK;
}
