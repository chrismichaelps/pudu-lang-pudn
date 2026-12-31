/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * A small HTTP/1.1 client for byte ranges. An address that ends in a slash is
 * the folder of the object's paths; any other is its only file. The descriptor
 * lies beside it under the same name with .pudn added.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "pudn_net.h"
#include "pudn_sdk.h"
#include "tls.h"
#include "web.h"

#define WEB_URL_BYTES 2048u
#define WEB_HOST_BYTES 256u
#define WEB_HEAD_BYTES 16384u
#define WEB_BUFFER_BYTES 65536u
#define WEB_MAX_HOPS 5
#define WEB_MAX_INTERIM 4
#define WEB_TICK_MS 250
#define WEB_NO_FILE UINT32_MAX

typedef struct {
  int secure;
  char host[WEB_HOST_BYTES];
  uint16_t port;
  const char *authority;            /* As written, for the Host header */
  size_t authority_len;
  const char *path;                 /* With its query; may be empty */
} web_url;

struct sdk_web {
  char address[PUDN_URI_SOURCE_BYTES];
  int nearby;

  int fd;                           /* -1 when closed */
  sdk_tls *tls;
  int secure;
  char host[WEB_HOST_BYTES];
  uint16_t port;
  uint8_t *buffer;
  size_t at, have;

  uint64_t body;                    /* Bytes left of this body, or of this piece of it */
  int chunked;
  int until_close;
  int keep;                         /* The connection can carry another request */

  const pudn_descriptor *desc;
  uint32_t file;                    /* Whose final address url holds */
  char url[WEB_URL_BYTES];
  uint64_t from, to;                /* Content bytes still to give */
  uint64_t part_to;                 /* Where the current answer should end */
};

static int parse_url(const char *text, web_url *out) {
  memset(out, 0, sizeof(*out));
  out->secure = strncmp(text, "https://", 8u) == 0;

  if (!out->secure && strncmp(text, "http://", 7u) != 0) {
    return 0;
  }

  out->authority = text + (out->secure ? 8 : 7);
  out->authority_len = strcspn(out->authority, "/?");
  out->path = out->authority + out->authority_len;
  out->port = out->secure ? 443u : 80u;

  const char *end = out->authority + out->authority_len;
  const char *host = out->authority;
  const char *host_end = memchr(host, host[0] == '[' ? ']' : ':', out->authority_len);
  const char *colon = host_end == NULL ? end : host_end;

  if (host[0] == '[') {
    if (host_end == NULL) {
      return 0;
    }

    ++host;
    colon = host_end + 1;
  }

  size_t len = (size_t)((host_end == NULL ? end : host_end) - host);

  if (len == 0u || len >= sizeof(out->host)) {
    return 0;
  }

  memcpy(out->host, host, len);

  if (colon < end) {
    char *stop = NULL;
    unsigned long port = colon[0] == ':' && colon[1] >= '0' && colon[1] <= '9' ? strtoul(colon + 1, &stop, 10) : 0u;

    if (stop != end || port == 0u || port > 65535u) {
      return 0;
    }

    out->port = (uint16_t)port;
  }

  return 1;
}

int32_t sdk_web_open(const char *address, int nearby, sdk_web **out) {
  web_url url;

  *out = NULL;

  if (!pudn_web_address_is_valid(address) || !parse_url(address, &url)) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_web *w = (sdk_web *)calloc(1u, sizeof(*w));
  uint8_t *buffer = (uint8_t *)malloc(WEB_BUFFER_BYTES);

  if (w == NULL || buffer == NULL) {
    free(w);
    free(buffer);

    return PUDN_SDK_ERR_OOM;
  }

  snprintf(w->address, sizeof(w->address), "%s", address);
  w->buffer = buffer;
  w->nearby = nearby;
  w->fd = -1;
  w->file = WEB_NO_FILE;
  *out = w;

  return PUDN_SDK_OK;
}

static void hang_up(sdk_web *w) {
  sdk_tls_close(w->tls);
  w->tls = NULL;

  if (w->fd >= 0) {
    close(w->fd);
  }

  w->fd = -1;
  w->at = 0u;
  w->have = 0u;
  w->body = 0u;
  w->chunked = 0;
  w->keep = 0;
}

void sdk_web_close(sdk_web *w) {
  if (w != NULL) {
    hang_up(w);
    free(w->buffer);
    free(w);
  }
}

/* A link from a stranger must not make us ask servers only we can reach */
static int may_ask(const sdk_web *w) {
  pudn_endpoint far;
  uint8_t ip[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };

  if (w->nearby) {
    return 1;
  }

  if (pudn_net_address(w->fd, 1, &far) != PUDN_PLAYER_OK) {
    return 0;
  }

  far.host[strcspn(far.host, "%")] = '\0';

  return (inet_pton(AF_INET, far.host, ip + 12) == 1 || inet_pton(AF_INET6, far.host, ip) == 1) &&
         pudn_net_scope_of(ip) == PUDN_SCOPE_PUBLIC && !pudn_net_is_local(far.host);
}

static int32_t reach(sdk_web *w, const web_url *url) {
  if (w->fd >= 0 && w->keep && w->body == 0u && !w->chunked && w->at == w->have && w->secure == url->secure && w->port == url->port &&
      strcmp(w->host, url->host) == 0) {
    return PUDN_SDK_OK;
  }

  hang_up(w);
  w->fd = pudn_net_connect(url->host, url->port, PUDN_NET_CONNECT_TIMEOUT_MS);

  if (w->fd < 0) {
    w->fd = -1;

    return PUDN_SDK_ERR_NET;
  }

  struct timeval tick = { 0, WEB_TICK_MS * 1000 };

  (void)setsockopt(w->fd, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof(tick));
  pudn_net_no_sigpipe(w->fd);

  if (!may_ask(w) || (url->secure && sdk_tls_open(w->fd, url->host, &w->tls) != PUDN_SDK_OK)) {
    hang_up(w);

    return PUDN_SDK_ERR_NET;
  }

  w->secure = url->secure;
  w->port = url->port;
  snprintf(w->host, sizeof(w->host), "%s", url->host);

  return PUDN_SDK_OK;
}

/* More bytes from the wire: 1, or 0 at the end, or less on trouble */
static int fill(sdk_web *w) {
  ssize_t n = -1;

  if (w->tls != NULL) {
    n = sdk_tls_read(w->tls, w->buffer, WEB_BUFFER_BYTES);
  } else {
    while (!pudn_net_is_expired()) {
      n = recv(w->fd, w->buffer, WEB_BUFFER_BYTES, 0);

      if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        break;
      }
    }
  }

  w->at = 0u;
  w->have = n > 0 ? (size_t)n : 0u;

  return n > 0 ? 1 : n == 0 ? 0 : -1;
}

/* One line without its ending, cut to what fits: servers send headers of many kilobytes */
static int32_t read_line(sdk_web *w, char *out, size_t cap) {
  size_t len = 0u;

  for (size_t seen = 0u; seen < WEB_HEAD_BYTES; ++seen) {
    if (w->at == w->have && fill(w) <= 0) {
      return PUDN_SDK_ERR_NET;
    }

    char c = (char)w->buffer[w->at++];

    if (c == '\n') {
      out[len > 0u && out[len - 1u] == '\r' ? len - 1u : len] = '\0';

      return PUDN_SDK_OK;
    }

    if (c == '\0') {
      return PUDN_SDK_ERR_NET;
    }

    if (len + 1u < cap) {
      out[len++] = c;
    }
  }

  return PUDN_SDK_ERR_NET;
}

typedef struct {
  int status;
  int has_length;
  uint64_t length;
  char location[WEB_URL_BYTES];
} web_reply;

static int32_t read_one_head(sdk_web *w, web_reply *reply) {
  char line[WEB_URL_BYTES + 64u];
  size_t total = 0u;
  int minor = 0;

  memset(reply, 0, sizeof(*reply));

  if (read_line(w, line, sizeof(line)) != PUDN_SDK_OK || sscanf(line, "HTTP/1.%1d %3d", &minor, &reply->status) != 2) {
    return PUDN_SDK_ERR_NET;
  }

  w->keep = minor == 1;
  w->chunked = 0;

  for (;;) {
    if (read_line(w, line, sizeof(line)) != PUDN_SDK_OK || (total += strlen(line)) > WEB_HEAD_BYTES) {
      return PUDN_SDK_ERR_NET;
    }

    if (line[0] == '\0') {
      break;
    }

    char *value = strchr(line, ':');

    if (value == NULL) {
      return PUDN_SDK_ERR_NET;
    }

    *value++ = '\0';
    value += strspn(value, " \t");

    if (strcasecmp(line, "Content-Length") == 0) {
      char *end = NULL;

      reply->length = strtoull(value, &end, 10);
      reply->has_length = value[0] >= '0' && value[0] <= '9' && end[strspn(end, " \t")] == '\0';
    } else if (strcasecmp(line, "Transfer-Encoding") == 0) {
      w->chunked = strcasecmp(value, "chunked") == 0;

      if (!w->chunked) {
        return PUDN_SDK_ERR_NET;
      }
    } else if (strcasecmp(line, "Content-Encoding") == 0 && strcasecmp(value, "identity") != 0) {
      return PUDN_SDK_ERR_NET;
    } else if (strcasecmp(line, "Connection") == 0 && strncasecmp(value, "close", 5u) == 0) {
      w->keep = 0;
    } else if (strcasecmp(line, "Location") == 0) {
      if ((size_t)snprintf(reply->location, sizeof(reply->location), "%s", value) >= sizeof(reply->location)) {
        return PUDN_SDK_ERR_NET;
      }
    }
  }

  int empty = reply->status == 204 || reply->status == 304;

  w->until_close = !empty && !w->chunked && !reply->has_length;
  w->keep = w->keep && !w->until_close;
  w->body = empty || w->chunked ? 0u : w->until_close ? UINT64_MAX : reply->length;

  return PUDN_SDK_OK;
}

/* The final answer; a server may send a few interim ones before it */
static int32_t read_head(sdk_web *w, web_reply *reply) {
  for (int i = 0; i < WEB_MAX_INTERIM; ++i) {
    int32_t rc = read_one_head(w, reply);

    if (rc != PUDN_SDK_OK || reply->status < 100 || reply->status >= 200) {
      return rc;
    }
  }

  return PUDN_SDK_ERR_NET;
}

/* Start the next piece of a chunked body; the last one leaves nothing */
static int32_t next_chunk(sdk_web *w) {
  char line[256];
  char *end = NULL;

  if (read_line(w, line, sizeof(line)) != PUDN_SDK_OK || (line[0] == '\0' && read_line(w, line, sizeof(line)) != PUDN_SDK_OK)) {
    return PUDN_SDK_ERR_NET;
  }

  w->body = strtoull(line, &end, 16);

  if (end == line || line[0] == '-' || w->body > (uint64_t)1 << 62) {
    return PUDN_SDK_ERR_NET;
  }

  if (w->body == 0u) {
    w->chunked = 0;

    while (line[0] != '\0') {
      if (read_line(w, line, sizeof(line)) != PUDN_SDK_OK) {
        return PUDN_SDK_ERR_NET;
      }
    }
  }

  return PUDN_SDK_OK;
}

/* Some bytes of the body; none at its end */
static int32_t read_body(sdk_web *w, uint8_t *out, size_t cap, size_t *got) {
  *got = 0u;

  if (w->chunked && w->body == 0u && next_chunk(w) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_NET;
  }

  if (w->body == 0u || cap == 0u) {
    return PUDN_SDK_OK;
  }

  if (w->at == w->have) {
    int more = fill(w);

    if (more <= 0) {
      w->body = 0u;
      w->keep = 0;

      return more == 0 && w->until_close ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
    }
  }

  size_t take = w->have - w->at < cap ? w->have - w->at : cap;

  take = w->body < take ? (size_t)w->body : take;
  memcpy(out, w->buffer + w->at, take);
  w->at += take;
  w->body -= w->until_close ? 0u : take;
  *got = take;

  return PUDN_SDK_OK;
}

static int32_t send_request(sdk_web *w, const web_url *url, uint64_t from, uint64_t to) {
  char text[WEB_URL_BYTES + 1024u];
  char range[80] = "";

  if (to > from) {
    snprintf(range, sizeof(range), "Range: bytes=%llu-%llu\r\n", (unsigned long long)from, (unsigned long long)to - 1u);
  }

  int len = snprintf(text, sizeof(text), "GET %s%s HTTP/1.1\r\nHost: %.*s\r\nUser-Agent: pudn/%s\r\nAccept-Encoding: identity\r\n%s\r\n",
                     url->path[0] == '/' ? "" : "/", url->path, (int)url->authority_len, url->authority, PUDN_SDK_VERSION, range);

  if (len < 0 || (size_t)len >= sizeof(text)) {
    return PUDN_SDK_ERR_NET;
  }

  return w->tls != NULL ? sdk_tls_write(w->tls, text, (size_t)len)
                        : pudn_net_send_all(w->fd, text, (size_t)len) == PUDN_PLAYER_OK ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

/* Where a redirect leads; never from a secure address to an open one */
static int follow(char url[WEB_URL_BYTES], const web_url *from, const char *location) {
  char next[WEB_URL_BYTES];
  int len = location[0] == '/' && location[1] != '/'
    ? snprintf(next, sizeof(next), "http%s://%.*s%s", from->secure ? "s" : "", (int)from->authority_len, from->authority, location)
    : snprintf(next, sizeof(next), "%s", location);

  next[strcspn(next, "#")] = '\0';

  if (len < 0 || (size_t)len >= sizeof(next) || !pudn_web_text_is_valid(next) || (from->secure && strncmp(next, "https://", 8u) != 0)) {
    return 0;
  }

  memcpy(url, next, sizeof(next));

  return 1;
}

/* Ask for url, leaving in it the address that answered */
static int32_t ask(sdk_web *w, char url[WEB_URL_BYTES], uint64_t from, uint64_t to, web_reply *reply) {
  for (int hop = 0; hop < WEB_MAX_HOPS; ++hop) {
    web_url at;

    if (!parse_url(url, &at)) {
      return PUDN_SDK_ERR_NET;
    }

    int reused = w->fd >= 0 && w->keep;
    int32_t rc = reach(w, &at);

    rc = rc == PUDN_SDK_OK ? send_request(w, &at, from, to) : rc;
    rc = rc == PUDN_SDK_OK ? read_head(w, reply) : rc;

    if (rc != PUDN_SDK_OK) {
      hang_up(w);

      if (reused && !pudn_net_is_expired()) {
        continue; /* The server had closed the idle connection */
      }

      return rc;
    }

    if (reply->status < 300 || reply->status >= 400) {
      return PUDN_SDK_OK;
    }

    hang_up(w);

    if (!follow(url, &at, reply->location)) {
      return PUDN_SDK_ERR_NET;
    }
  }

  return PUDN_SDK_ERR_NET;
}

int32_t sdk_web_descriptor(sdk_web *w, pudn_buf *out) {
  char url[WEB_URL_BYTES];
  uint8_t chunk[8192];
  web_reply reply;
  size_t got = 0u;
  size_t start = strcspn(w->address, ":") + 3u;
  size_t query = start + strcspn(w->address + start, "?");
  size_t path = start + strcspn(w->address + start, "/?");
  size_t end = query > path && w->address[query - 1u] == '/' ? query - 1u : query;

  snprintf(url, sizeof(url), "%.*s%s.pudn%s", (int)end, w->address, end == path ? "/" : "", w->address + query);

  int32_t rc = ask(w, url, 0u, 0u, &reply);

  if (rc == PUDN_SDK_OK && reply.status != 200) {
    hang_up(w);

    return PUDN_SDK_ERR_NOT_FOUND;
  }

  do {
    rc = rc == PUDN_SDK_OK ? read_body(w, chunk, sizeof(chunk), &got) : rc;

    if (rc == PUDN_SDK_OK) {
      pudn_buf_put(out, (const char *)chunk, got);
      rc = out->failed ? PUDN_SDK_ERR_OOM : out->len > PUDN_MAX_DESC_BYTES ? PUDN_SDK_ERR_NET : PUDN_SDK_OK;
    }
  } while (rc == PUDN_SDK_OK && got > 0u);

  return rc;
}

int32_t sdk_web_seek(sdk_web *w, const pudn_descriptor *desc, uint64_t from, uint64_t to) {
  size_t len = strlen(w->address);

  if (desc->file_count > 1u && w->address[len - 1u] != '/') {
    return PUDN_SDK_ERR_NET;
  }

  if (w->body > 0u || w->chunked) {
    hang_up(w); /* The rest of an answer nobody wants */
  }

  w->desc = desc;
  w->from = from;
  w->to = to;
  w->part_to = from;

  return PUDN_SDK_OK;
}

static int32_t name_file(sdk_web *w, uint32_t file) {
  if (w->file == file) {
    return PUDN_SDK_OK;
  }

  pudn_buf url = { NULL, 0u, 0u, 0 };
  size_t len = strlen(w->address);

  pudn_buf_text(&url, w->address);

  if (w->address[len - 1u] == '/') {
    pudn_percent_encode(&url, w->desc->files[file].rel_path, 1);
  }

  int ok = !url.failed && url.len < sizeof(w->url);

  if (ok) {
    memcpy(w->url, url.data, url.len + 1u);
    w->file = file;
  }

  pudn_buf_free(&url);

  return ok ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

/* Ask for the part of the wanted range that lies in one file */
static int32_t begin_part(sdk_web *w) {
  uint32_t file = 0u;

  while (file < w->desc->file_count && w->from >= w->desc->files[file].offset + w->desc->files[file].length) {
    ++file;
  }

  if (file == w->desc->file_count || name_file(w, file) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_NET;
  }

  const pudn_bundle_file *f = &w->desc->files[file];
  uint64_t start = w->from - f->offset;
  uint64_t stop = w->to < f->offset + f->length ? w->to - f->offset : f->length;
  web_reply reply;
  int32_t rc = ask(w, w->url, start, stop, &reply);

  if (rc != PUDN_SDK_OK) {
    w->file = WEB_NO_FILE;

    return rc;
  }

  /* A server without ranges is of use only when the whole file is wanted */
  int partial = reply.status == 206 || (reply.status == 200 && start == 0u && stop == f->length);

  if (!partial || (reply.has_length && !w->chunked && reply.length != stop - start)) {
    w->file = WEB_NO_FILE;
    hang_up(w);

    return PUDN_SDK_ERR_NET;
  }

  w->part_to = w->from + (stop - start);

  return PUDN_SDK_OK;
}

/* Leave the connection ready for another request, or closed */
static void end_part(sdk_web *w) {
  uint8_t extra;
  size_t got = 0u;

  if ((w->chunked && w->body == 0u && read_body(w, &extra, 1u, &got) != PUDN_SDK_OK) || got > 0u || w->body > 0u || w->until_close) {
    hang_up(w);
  }
}

int32_t sdk_web_read(sdk_web *w, uint8_t *out, size_t cap, size_t *got) {
  *got = 0u;

  if (w->from >= w->to) {
    return PUDN_SDK_OK;
  }

  if (w->from >= w->part_to) {
    int32_t rc = begin_part(w);

    if (rc != PUDN_SDK_OK) {
      return rc;
    }
  }

  uint64_t left = w->part_to - w->from;
  int32_t rc = read_body(w, out, left < cap ? (size_t)left : cap, got);

  if (rc != PUDN_SDK_OK || *got == 0u) {
    hang_up(w);
    w->from = w->to;

    return PUDN_SDK_ERR_NET;
  }

  w->from += *got;

  if (w->from == w->part_to) {
    end_part(w);
  }

  return PUDN_SDK_OK;
}
