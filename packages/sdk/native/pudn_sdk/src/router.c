/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Two ways to ask for a port, tried in order: the small binary protocol on the
 * gateway's port 5351, then a device search followed by an HTTP request. A
 * router is trusted for nothing but the port number it answers with.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <net/route.h>
#include <sys/sysctl.h>
#endif
#include "engine.h"
#include "router.h"

#define GATEWAY_SERVICE_PORT 5351u
#define SEARCH_PLACE "239.255.255.250:1900"
#define LEASE_SEC 3600u
#define RETRY_SEC 600u
#define STEP_MS 250u
#define ANSWER_MS 1000
#define SEARCH_MS 2500
#define HTTP_BYTES 65536u
#define PORT_TRIES 4u

typedef enum { PASS_UDP = 0, PASS_TCP = 1 } pass_kind;

typedef struct {
  char gateway[PUDN_NET_ENDPOINT_BYTES];
  char control[PUDN_NET_ENDPOINT_BYTES];
  char path[256];
  char service[96];
} router_contact;

typedef struct {
  int (*find)(const sdk_router *r, router_contact *c);
  /* Returns the outside port, or 0; lease 0 takes the request back */
  uint16_t (*pass)(const router_contact *c, pass_kind kind, uint16_t inside, uint16_t outside, uint32_t lease);
} router_method;

struct sdk_router {
  pthread_mutex_t lock;
  _Atomic int stopping;
  pthread_t thread;
  uint16_t inside;
  uint16_t outside;
  char gateway[PUDN_NET_ENDPOINT_BYTES];
  char search[PUDN_NET_ENDPOINT_BYTES];
};

/* The machine that traffic for the internet goes to */
#ifdef __APPLE__
static int default_gateway(char out[INET_ADDRSTRLEN]) {
  int mib[6] = { CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY };
  size_t size = 0u;
  int found = 0;

  if (sysctl(mib, 6, NULL, &size, NULL, 0) != 0 || size == 0u) {
    return 0;
  }

  char *routes = (char *)malloc(size);

  if (routes == NULL || sysctl(mib, 6, routes, &size, NULL, 0) != 0) {
    free(routes);

    return 0;
  }

  for (size_t at = 0u; !found && at + sizeof(struct rt_msghdr) <= size;) {
    struct rt_msghdr head;

    memcpy(&head, routes + at, sizeof(head));

    if (head.rtm_msglen < sizeof(head) || at + head.rtm_msglen > size) {
      break;
    }

    struct sockaddr_in to, via;
    size_t first = at + sizeof(head);
    size_t end = at + head.rtm_msglen;

    if ((head.rtm_addrs & (RTA_DST | RTA_GATEWAY)) == (RTA_DST | RTA_GATEWAY) && first < end) {
      size_t step = (uint8_t)routes[first] == 0u ? 4u : (((size_t)(uint8_t)routes[first] + 3u) & ~(size_t)3u);

      memset(&to, 0, sizeof(to));
      memcpy(&to, routes + first, step < sizeof(to) ? step : sizeof(to));

      if (first + step + sizeof(via) <= end) {
        memcpy(&via, routes + first + step, sizeof(via));
        found = to.sin_addr.s_addr == INADDR_ANY && via.sin_family == AF_INET &&
                inet_ntop(AF_INET, &via.sin_addr, out, INET_ADDRSTRLEN) != NULL;
      }
    }

    at += head.rtm_msglen;
  }

  free(routes);

  return found;
}
#else
static int default_gateway(char out[INET_ADDRSTRLEN]) {
  char line[256];
  int found = 0;
  FILE *fp = fopen("/proc/net/route", "r");

  while (fp != NULL && !found && fgets(line, sizeof(line), fp) != NULL) {
    unsigned to = 1u;
    unsigned via = 0u;

    if (sscanf(line, "%*s %x %x", &to, &via) == 2 && to == 0u && via != 0u) {
      struct in_addr addr;

      addr.s_addr = (in_addr_t)via;
      found = inet_ntop(AF_INET, &addr, out, INET_ADDRSTRLEN) != NULL;
    }
  }

  if (fp != NULL) {
    fclose(fp);
  }

  return found;
}
#endif

static int v4_of(const char *place, struct sockaddr_in *out) {
  pudn_endpoint ep;

  memset(out, 0, sizeof(*out));
  out->sin_family = AF_INET;

  if (pudn_endpoint_parse(place, &ep) != PUDN_PLAYER_OK) {
    return 0;
  }

  out->sin_port = htons(ep.port);

  return inet_pton(AF_INET, ep.host, &out->sin_addr) == 1;
}

/* The small binary protocol */

static int find_gateway(const sdk_router *r, router_contact *c) {
  char host[INET_ADDRSTRLEN];

  if (r->gateway[0] != '\0') {
    snprintf(c->gateway, sizeof(c->gateway), "%s", r->gateway);

    return 1;
  }

  if (!default_gateway(host)) {
    return 0;
  }

  snprintf(c->gateway, sizeof(c->gateway), "%s:%u", host, GATEWAY_SERVICE_PORT);

  return 1;
}

static uint16_t pass_by_gateway(const router_contact *c, pass_kind kind, uint16_t inside, uint16_t outside, uint32_t lease) {
  struct sockaddr_in to;
  uint8_t ask[12] = { 0u, (uint8_t)(kind + 1), 0u, 0u, (uint8_t)(inside >> 8), (uint8_t)inside,
                      (uint8_t)(outside >> 8), (uint8_t)outside, (uint8_t)(lease >> 24), (uint8_t)(lease >> 16),
                      (uint8_t)(lease >> 8), (uint8_t)lease };
  uint8_t got[16];
  uint16_t port = 0u;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);

  /* Connected, so only the gateway itself is heard */
  if (fd < 0 || !v4_of(c->gateway, &to) || connect(fd, (const struct sockaddr *)&to, sizeof(to)) != 0) {
    if (fd >= 0) {
      close(fd);
    }

    return 0u;
  }

  for (int attempt = 0; attempt < 2 && port == 0u; ++attempt) {
    struct pollfd pfd = { fd, POLLIN, 0 };

    if (send(fd, ask, sizeof(ask), 0) != (ssize_t)sizeof(ask) || poll(&pfd, 1u, ANSWER_MS) <= 0 ||
        recv(fd, got, sizeof(got), 0) != (ssize_t)sizeof(got)) {
      continue;
    }

    if (got[0] == 0u && got[1] == 128u + ask[1] && got[2] == 0u && got[3] == 0u && got[8] == ask[4] && got[9] == ask[5]) {
      port = (uint16_t)((uint16_t)got[10] << 8 | got[11]);
      break;
    }
  }

  close(fd);

  return port;
}

/* Device search and HTTP */

/* Sends one request to the device and returns its whole reply, or NULL */
static char *http_call(const char *place, const char *request, size_t len) {
  pudn_endpoint ep;
  char *reply = NULL;
  size_t got = 0u;
  int32_t fd = pudn_endpoint_parse(place, &ep) == PUDN_PLAYER_OK ? pudn_net_connect(ep.host, ep.port, PUDN_NET_CONNECT_TIMEOUT_MS) : -1;

  if (fd < 0) {
    return NULL;
  }

  struct timeval tv = { 3, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  uint64_t deadline = sdk_now_ms() + 6000u;

  if (pudn_net_send_all(fd, request, len) == PUDN_PLAYER_OK && (reply = (char *)malloc(HTTP_BYTES)) != NULL) {
    ssize_t n = 1;

    while (n > 0 && got + 1u < HTTP_BYTES && sdk_now_ms() < deadline) {
      n = recv(fd, reply + got, HTTP_BYTES - 1u - got, 0);
      got += n > 0 ? (size_t)n : 0u;
    }

    reply[got] = '\0';
  }

  close(fd);

  return reply;
}

/* Text between <name> and </name>, looked for between from and to */
static int read_tag(const char *from, const char *to, const char *name, char *out, size_t cap) {
  char open_tag[64];
  size_t open_len = (size_t)snprintf(open_tag, sizeof(open_tag), "<%s>", name);
  const char *start = strstr(from, open_tag);
  const char *end = start != NULL ? strchr(start + open_len, '<') : NULL;

  if (end == NULL || end > to) {
    return 0;
  }

  start += open_len;

  while (start < end && isspace((unsigned char)*start)) {
    ++start;
  }

  while (end > start && isspace((unsigned char)end[-1])) {
    --end;
  }

  if (end == start || (size_t)(end - start) >= cap) {
    return 0;
  }

  memcpy(out, start, (size_t)(end - start));
  out[end - start] = '\0';

  return 1;
}

/* Text that goes into a request line must not be able to end it */
static int is_plain(const char *text) {
  for (const char *p = text; *p != '\0'; ++p) {
    if (*p <= ' ' || *p > '~' || *p == '"' || *p == '<' || *p == '>') {
      return 0;
    }
  }

  return text[0] != '\0';
}

/* Splits http://host:port/path */
static int read_address(const char *url, char place[PUDN_NET_ENDPOINT_BYTES], char *path, size_t cap) {
  if (strncasecmp(url, "http://", 7u) != 0 || !is_plain(url)) {
    return 0;
  }

  const char *host = url + 7;
  size_t len = strcspn(host, "/");
  int has_port = memchr(host, ':', len) != NULL;

  if (len == 0u || len + 4u > PUDN_NET_ENDPOINT_BYTES || strlen(host + len) + 2u > cap) {
    return 0;
  }

  snprintf(place, PUDN_NET_ENDPOINT_BYTES, "%.*s%s", (int)len, host, has_port ? "" : ":80");
  snprintf(path, cap, "%s", host[len] != '\0' ? host + len : "/");

  return 1;
}

/* Some service that can pass ports, named in the device's description */
static int read_description(const char *text, router_contact *c) {
  static const char *const SERVICES[] = {
    "urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANIPConnection:2",
    "urn:schemas-upnp-org:service:WANPPPConnection:1"
  };

  for (const char *at = strstr(text, "<service>"); at != NULL; at = strstr(at + 1, "<service>")) {
    const char *end = strstr(at, "</service>");
    char control[256];

    if (end == NULL || !read_tag(at, end, "serviceType", c->service, sizeof(c->service)) ||
        !read_tag(at, end, "controlURL", control, sizeof(control)) || !is_plain(control)) {
      continue;
    }

    for (size_t i = 0u; i < sizeof(SERVICES) / sizeof(SERVICES[0]); ++i) {
      if (strcmp(c->service, SERVICES[i]) == 0) {
        char place[PUDN_NET_ENDPOINT_BYTES];

        /* A full address must stay on the device that described itself */
        if (strncasecmp(control, "http://", 7u) == 0) {
          return read_address(control, place, c->path, sizeof(c->path)) && strcmp(place, c->control) == 0;
        }

        return snprintf(c->path, sizeof(c->path), "%s%s", control[0] == '/' ? "" : "/", control) < (int)sizeof(c->path);
      }
    }
  }

  return 0;
}

/* Only a device that describes itself at its own address is believed */
static int try_device(const char *reply, const struct sockaddr_in *from, router_contact *c) {
  char url[256];
  char host[INET_ADDRSTRLEN];
  pudn_endpoint ep;
  const char *line = reply;

  while (line != NULL && strncasecmp(line, "location:", 9u) != 0) {
    line = strchr(line, '\n');
    line = line != NULL ? line + 1 : NULL;
  }

  if (line == NULL) {
    return 0;
  }

  line += 9;

  while (*line == ' ' || *line == '\t') {
    ++line;
  }

  size_t len = strcspn(line, "\r\n \t");

  if (len >= sizeof(url)) {
    return 0;
  }

  memcpy(url, line, len);
  url[len] = '\0';

  if (!read_address(url, c->control, c->path, sizeof(c->path)) || pudn_endpoint_parse(c->control, &ep) != PUDN_PLAYER_OK ||
      inet_ntop(AF_INET, &from->sin_addr, host, sizeof(host)) == NULL || strcmp(ep.host, host) != 0) {
    return 0;
  }

  char request[512];
  int size = snprintf(request, sizeof(request), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", c->path, c->control);
  char *text = http_call(c->control, request, (size_t)size);
  int found = text != NULL && read_description(text, c);

  free(text);

  return found;
}

static int find_device(const sdk_router *r, router_contact *c) {
  static const char *const TARGETS[] = {
    "urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2"
  };
  const char *place = r->search[0] != '\0' ? r->search : SEARCH_PLACE;
  struct sockaddr_in to;
  int found = 0;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);

  if (fd < 0 || !v4_of(place, &to)) {
    if (fd >= 0) {
      close(fd);
    }

    return 0;
  }

  for (size_t i = 0u; i < sizeof(TARGETS) / sizeof(TARGETS[0]); ++i) {
    char search[256];
    int len = snprintf(search, sizeof(search), "M-SEARCH * HTTP/1.1\r\nHOST: %s\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n",
                       place, TARGETS[i]);

    (void)sendto(fd, search, (size_t)len, 0, (const struct sockaddr *)&to, sizeof(to));
  }

  uint64_t deadline = sdk_now_ms() + SEARCH_MS;

  while (!found && sdk_now_ms() < deadline && !atomic_load(&r->stopping)) {
    char reply[2048];
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);
    struct pollfd pfd = { fd, POLLIN, 0 };

    if (poll(&pfd, 1u, (int)STEP_MS) <= 0) {
      continue;
    }

    ssize_t n = recvfrom(fd, reply, sizeof(reply) - 1u, 0, (struct sockaddr *)&from, &from_len);

    if (n > 0) {
      reply[n] = '\0';
      found = try_device(reply, &from, c);
    }
  }

  close(fd);

  return found;
}

static int device_call(const router_contact *c, const char *action, const char *arguments) {
  char body[1200];
  char request[2048];
  int size = snprintf(body, sizeof(body),
                      "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                      "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>",
                      action, c->service, arguments, action);
  int len = snprintf(request, sizeof(request),
                     "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"%s#%s\"\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
                     c->path, c->control, c->service, action, size, body);
  int status = 0;

  if (size >= (int)sizeof(body) || len >= (int)sizeof(request)) {
    return 0;
  }

  char *reply = http_call(c->control, request, (size_t)len);

  if (reply != NULL) {
    (void)sscanf(reply, "HTTP/%*d.%*d %d", &status);
  }

  free(reply);

  return status == 200;
}

/* This machine's address as the device sees it */
static int own_address(const router_contact *c, char out[PUDN_NET_HOST_BYTES]) {
  pudn_endpoint ep, local;
  int32_t fd = pudn_endpoint_parse(c->control, &ep) == PUDN_PLAYER_OK ? pudn_net_connect(ep.host, ep.port, PUDN_NET_CONNECT_TIMEOUT_MS) : -1;
  int ok = fd >= 0 && pudn_net_address(fd, 0, &local) == PUDN_PLAYER_OK;

  if (ok) {
    memcpy(out, local.host, PUDN_NET_HOST_BYTES);
  }

  if (fd >= 0) {
    close(fd);
  }

  return ok;
}

static uint16_t pass_by_device(const router_contact *c, pass_kind kind, uint16_t inside, uint16_t outside, uint32_t lease) {
  char arguments[700];
  char self[PUDN_NET_HOST_BYTES];
  const char *protocol = kind == PASS_TCP ? "TCP" : "UDP";

  if (lease == 0u) {
    snprintf(arguments, sizeof(arguments),
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>%s</NewProtocol>", (unsigned)outside, protocol);

    return device_call(c, "DeletePortMapping", arguments) ? outside : 0u;
  }

  if (!own_address(c, self)) {
    return 0u;
  }

  /* Some devices only accept mappings that never end; ours is still removed */
  const uint32_t leases[] = { lease, 0u };

  for (size_t i = 0u; i < 2u; ++i) {
    snprintf(arguments, sizeof(arguments),
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>%s</NewProtocol>"
             "<NewInternalPort>%u</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"
             "<NewPortMappingDescription>PUDN</NewPortMappingDescription><NewLeaseDuration>%u</NewLeaseDuration>",
             (unsigned)outside, protocol, (unsigned)inside, self, (unsigned)leases[i]);

    if (device_call(c, "AddPortMapping", arguments)) {
      return outside;
    }
  }

  return 0u;
}

static const router_method METHODS[] = { { find_gateway, pass_by_gateway }, { find_device, pass_by_device } };

/* Both kinds must come through on one number, or neither stays */
static uint16_t pass_both(const router_method *m, const router_contact *c, uint16_t inside, uint16_t wanted) {
  for (uint32_t i = 0u; i < PORT_TRIES; ++i) {
    uint16_t tcp = m->pass(c, PASS_TCP, inside, wanted, LEASE_SEC);

    if (tcp != 0u) {
      uint16_t udp = m->pass(c, PASS_UDP, inside, tcp, LEASE_SEC);

      if (udp == tcp) {
        return tcp;
      }

      (void)m->pass(c, PASS_TCP, inside, tcp, 0u);

      if (udp != 0u) {
        (void)m->pass(c, PASS_UDP, inside, udp, 0u);
      }
    } else if (i > 0u) {
      return 0u;
    }

    wanted = (uint16_t)(20000u + (sdk_now_ms() * 7919u + i) % 40000u);
  }

  return 0u;
}

static void rest(const sdk_router *r, uint32_t seconds) {
  for (uint64_t until = sdk_now_ms() + (uint64_t)seconds * 1000u; sdk_now_ms() < until && !atomic_load(&r->stopping);) {
    usleep(STEP_MS * 1000u);
  }
}

static void set_outside(sdk_router *r, uint16_t port) {
  pthread_mutex_lock(&r->lock);
  r->outside = port;
  pthread_mutex_unlock(&r->lock);
}

static void *router_main(void *arg) {
  sdk_router *r = (sdk_router *)arg;

  while (!atomic_load(&r->stopping)) {
    for (size_t i = 0u; i < sizeof(METHODS) / sizeof(METHODS[0]) && !atomic_load(&r->stopping); ++i) {
      const router_method *m = &METHODS[i];
      router_contact c;

      memset(&c, 0, sizeof(c));

      uint16_t port = m->find(r, &c) ? pass_both(m, &c, r->inside, r->inside) : 0u;
      uint16_t held = port;

      while (port != 0u && !atomic_load(&r->stopping)) {
        held = port;
        set_outside(r, port);
        rest(r, LEASE_SEC / 2u);
        port = atomic_load(&r->stopping) ? 0u : pass_both(m, &c, r->inside, port);
      }

      set_outside(r, 0u);

      if (held != 0u && atomic_load(&r->stopping)) {
        (void)m->pass(&c, PASS_TCP, r->inside, held, 0u);
        (void)m->pass(&c, PASS_UDP, r->inside, held, 0u);
      }
    }

    rest(r, RETRY_SEC);
  }

  return NULL;
}

int32_t sdk_router_open(uint16_t port, const router_places *places, sdk_router **out) {
  sdk_router *r = (sdk_router *)calloc(1u, sizeof(*r));

  *out = NULL;

  if (r == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  r->inside = port;

  if (places != NULL) {
    snprintf(r->gateway, sizeof(r->gateway), "%s", places->gateway != NULL ? places->gateway : "");
    snprintf(r->search, sizeof(r->search), "%s", places->search != NULL ? places->search : "");
  }

  pthread_mutex_init(&r->lock, NULL);

  if (pthread_create(&r->thread, NULL, router_main, r) != 0) {
    pthread_mutex_destroy(&r->lock);
    free(r);

    return PUDN_SDK_ERR_OOM;
  }

  *out = r;

  return PUDN_SDK_OK;
}

uint16_t sdk_router_port(sdk_router *r) {
  if (r == NULL) {
    return 0u;
  }

  pthread_mutex_lock(&r->lock);

  uint16_t port = r->outside;

  pthread_mutex_unlock(&r->lock);

  return port;
}

void sdk_router_close(sdk_router *r) {
  if (r == NULL) {
    return;
  }

  atomic_store(&r->stopping, 1);
  pthread_join(r->thread, NULL);
  pthread_mutex_destroy(&r->lock);
  free(r);
}
