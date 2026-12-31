/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_net.h"

#define HTTP_REQUEST_TIMEOUT_SEC 3
#define HTTP_SEND_TIMEOUT_SEC 300 /* A paused player stops reading for a long time */
#define DESKTOP_ORIGIN "pudu://app"

typedef struct {
  int32_t status;
  const char *reason;
} status_text;

static const status_text STATUS_TEXTS[] = {
  { 200, "OK" }, { 201, "Created" }, { 202, "Accepted" }, { 204, "No Content" }, { 206, "Partial Content" },
  { 400, "Bad Request" }, { 401, "Unauthorized" }, { 403, "Forbidden" }, { 404, "Not Found" },
  { 405, "Method Not Allowed" }, { 409, "Conflict" }, { 413, "Content Too Large" },
  { 416, "Range Not Satisfiable" }, { 431, "Request Header Fields Too Large" },
  { 500, "Internal Server Error" }, { 502, "Bad Gateway" }, { 503, "Service Unavailable" }
};

static const char *reason_for(int32_t status) {
  for (size_t i = 0u; i < sizeof(STATUS_TEXTS) / sizeof(STATUS_TEXTS[0]); ++i) {
    if (STATUS_TEXTS[i].status == status) {
      return STATUS_TEXTS[i].reason;
    }
  }

  return "Unknown";
}

static void set_timeouts(int fd, int recv_sec, int send_sec) {
  struct timeval in = { recv_sec, 0 };
  struct timeval out = { send_sec, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &in, sizeof(in));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &out, sizeof(out));
}

/*
 * NAME
 *      pudn_http_header - look up a request header by case-insensitive name
 *
 * RETURN VALUE
 *      Returns how many times the header occurs; out receives the first value,
 *      trimmed, or an empty string.
 */
int32_t pudn_http_header(const pudn_http_request *req, const char *name, char *out, size_t cap) {
  size_t nlen = strlen(name);
  int32_t count = 0;

  out[0] = '\0';

  const char *line = strstr(req->head, "\r\n");

  while (line != NULL && line[2] != '\0' && line[2] != '\r') {
    line += 2;

    const char *end = strstr(line, "\r\n");
    size_t len = end != NULL ? (size_t)(end - line) : strlen(line);

    if (len > nlen && line[nlen] == ':' && strncasecmp(line, name, nlen) == 0) {
      const char *v = line + nlen + 1u;
      size_t vlen = len - nlen - 1u;

      while (vlen > 0u && (*v == ' ' || *v == '\t')) {
        ++v;
        --vlen;
      }

      while (vlen > 0u && (v[vlen - 1u] == ' ' || v[vlen - 1u] == '\t')) {
        --vlen;
      }

      if (count++ == 0 && vlen < cap) {
        memcpy(out, v, vlen);
        out[vlen] = '\0';
      }
    }

    line = end;
  }

  return count;
}

/* Decoded query parameter; returns PUDN_PLAYER_ERR_ARG when absent or malformed */
int32_t pudn_http_query(const pudn_http_request *req, const char *name, char *out, size_t cap) {
  size_t nlen = strlen(name);

  out[0] = '\0';

  for (const char *p = req->query; *p != '\0';) {
    const char *amp = strchr(p, '&');
    size_t len = amp != NULL ? (size_t)(amp - p) : strlen(p);

    if (len > nlen && p[nlen] == '=' && strncmp(p, name, nlen) == 0) {
      return pudn_percent_decode(p + nlen + 1u, len - nlen - 1u, out, cap);
    }

    if (amp == NULL) {
      break;
    }

    p = amp + 1;
  }

  return PUDN_PLAYER_ERR_ARG;
}

static int is_address_or_local(const char *host, size_t len) {
  if (len > 0u && host[0] == '[') {
    return 1;
  }

  if ((len == 9u && strncasecmp(host, "localhost", 9u) == 0) ||
      (len > 6u && strncasecmp(host + len - 6u, ".local", 6u) == 0)) {
    return 1;
  }

  for (size_t i = 0u; i < len; ++i) {
    if (!isdigit((unsigned char)host[i]) && host[i] != '.') {
      return 0;
    }
  }

  return len > 0u;
}

/*
 * A public DNS name in Host means a web page rebound its own name to this
 * machine (CWE-350). Only names that cannot be rebound are answered.
 */
static int host_is_trusted(const pudn_http_request *req) {
  char host[256];
  int32_t count = pudn_http_header(req, "Host", host, sizeof(host));

  if (count == 0) {
    return 1; /* No browser omits Host */
  }

  const char *colon = host[0] == '[' ? strchr(host, ']') : strchr(host, ':');
  size_t len = colon != NULL ? (size_t)(colon - host) : strlen(host);

  return count == 1 && is_address_or_local(host, len);
}

/*
 * Only pages served from this machine may read responses across origins. A
 * website cannot claim the desktop scheme, which only a native window serves.
 */
static void accept_origin(pudn_http_request *req) {
  char origin[256];

  if (pudn_http_header(req, "Origin", origin, sizeof(origin)) != 1) {
    return;
  }

  const char *host = strstr(origin, "://");

  if (host == NULL) {
    return;
  }

  host += 3;

  size_t len = strcspn(host, ":/");
  int local = (len == 9u && strncasecmp(host, "localhost", 9u) == 0) ||
              (len == 9u && strncmp(host, "127.0.0.1", 9u) == 0) || strncmp(host, "[::1]", 5u) == 0 ||
              strcmp(origin, DESKTOP_ORIGIN) == 0;

  if (local) {
    memcpy(req->origin, origin, sizeof(origin));
  }
}

static int32_t parse_head(pudn_http_request *req) {
  char target[PUDN_HTTP_MAX_TARGET_BYTES];
  const char *eol = strstr(req->head, "\r\n");
  const char *sp = strchr(req->head, ' ');

  if (eol == NULL || sp == NULL || sp > eol || (size_t)(sp - req->head) >= sizeof(req->method)) {
    return 400;
  }

  memcpy(req->method, req->head, (size_t)(sp - req->head));

  const char *start = sp + 1;
  const char *sp2 = strchr(start, ' ');

  if (sp2 == NULL || sp2 > eol || *start != '/' || strncmp(sp2 + 1, "HTTP/1.", 7u) != 0) {
    return 400;
  }

  size_t len = (size_t)(sp2 - start);

  if (len >= sizeof(target)) {
    return 431;
  }

  memcpy(target, start, len);
  target[len] = '\0';

  char *query = strchr(target, '?');

  if (query != NULL) {
    *query = '\0';
    snprintf(req->query, sizeof(req->query), "%s", query + 1);
  }

  if (pudn_percent_decode(target, strlen(target), req->path, sizeof(req->path)) != PUDN_PLAYER_OK) {
    return 400;
  }

  for (const char *p = req->path; *p != '\0'; ++p) {
    if ((unsigned char)*p < 0x20u || *p == '\\' ||
        (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || p[3] == '\0'))) {
      return 400;
    }
  }

  if (!host_is_trusted(req)) {
    return 403;
  }

  accept_origin(req);

  return 0;
}

/*
 * NAME
 *      pudn_http_read_request - read one complete, bounded HTTP/1.1 request
 *
 * SYNOPSIS
 *      int32_t pudn_http_read_request(int32_t fd, size_t max_body,
 *                                     pudn_http_request *out);
 *
 * DESCRIPTION
 *      Reads until the blank line and then exactly Content-Length bytes.
 *      Chunked bodies and repeated length headers are refused, which leaves no
 *      framing for a proxy to disagree about (CWE-444). Call
 *      pudn_http_request_free() whatever the result.
 *
 * RETURN VALUE
 *      Returns 0, an HTTP error status to send, or -1 when the peer is gone.
 */
int32_t pudn_http_read_request(int32_t fd, size_t max_body, pudn_http_request *out) {
  memset(out, 0, sizeof(*out));
  out->fd = fd;
  out->head = (char *)calloc(PUDN_HTTP_MAX_HEAD_BYTES + 1u, 1u);

  if (out->head == NULL) {
    return -1;
  }

  pudn_net_no_sigpipe(fd);
  set_timeouts(fd, HTTP_REQUEST_TIMEOUT_SEC, HTTP_SEND_TIMEOUT_SEC);

  size_t got = 0u;
  char *blank = NULL;

  while (blank == NULL) {
    if (got == PUDN_HTTP_MAX_HEAD_BYTES) {
      return 431;
    }

    ssize_t n = recv(fd, out->head + got, PUDN_HTTP_MAX_HEAD_BYTES - got, 0);

    if (n <= 0) {
      return -1;
    }

    got += (size_t)n;
    out->head[got] = '\0';
    blank = strstr(out->head, "\r\n\r\n");
  }

  size_t head_len = (size_t)(blank - out->head) + 4u;
  size_t extra = got - head_len;
  char value[64];

  unsigned long long length = 0u;

  char saved = out->head[head_len];

  out->head[head_len] = '\0';

  int32_t lengths = pudn_http_header(out, "Content-Length", value, sizeof(value));
  char *end = value;

  if (lengths == 1 && isdigit((unsigned char)value[0])) {
    length = strtoull(value, &end, 10);
  }

  char coding[64];

  if (pudn_http_header(out, "Transfer-Encoding", coding, sizeof(coding)) != 0 || lengths > 1 ||
      (lengths == 1 && (end == value || *end != '\0'))) {
    return 400;
  }

  int32_t status = parse_head(out);

  if (status != 0) {
    return status;
  }

  if (length > max_body) {
    return 413;
  }

  out->body_len = (size_t)length;
  out->body = (char *)calloc(out->body_len + 1u, 1u);

  if (out->body == NULL) {
    return 503;
  }

  out->head[head_len] = saved;

  size_t have = extra < out->body_len ? extra : out->body_len;

  memcpy(out->body, out->head + head_len, have);
  out->head[head_len] = '\0';

  if (pudn_net_recv_all(fd, out->body + have, out->body_len - have) != PUDN_PLAYER_OK) {
    return -1;
  }

  return 0;
}

void pudn_http_request_free(pudn_http_request *req) {
  free(req->head);
  free(req->body);
  req->head = NULL;
  req->body = NULL;
}

static void put_head(pudn_buf *buf, const pudn_http_request *req, int32_t status, const char *type, uint64_t len) {
  pudn_buf_printf(buf, "HTTP/1.1 %d %s\r\nContent-Length: %llu\r\nConnection: close\r\n"
                       "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n",
                  status, reason_for(status), (unsigned long long)len);

  if (type != NULL) {
    pudn_buf_printf(buf, "Content-Type: %s\r\n", type);
  }

  if (req->origin[0] != '\0') {
    pudn_buf_printf(buf, "Access-Control-Allow-Origin: %s\r\nVary: Origin\r\n"
                         "Access-Control-Allow-Methods: GET, HEAD, POST, DELETE, OPTIONS\r\n"
                         "Access-Control-Allow-Headers: Authorization, Content-Type, Range\r\n"
                         "Access-Control-Expose-Headers: Content-Length, Content-Range\r\n", req->origin);
  }
}

int32_t pudn_http_respond(const pudn_http_request *req, int32_t status, const char *type, const void *body, size_t len) {
  pudn_buf out = { NULL, 0u, 0u, 0 };

  put_head(&out, req, status, type, len);
  pudn_buf_text(&out, "\r\n");

  int32_t rc = out.failed ? PUDN_PLAYER_ERR_OOM : pudn_net_send_all(req->fd, out.data, out.len);

  if (rc == PUDN_PLAYER_OK && len > 0u && strcmp(req->method, "HEAD") != 0) {
    rc = pudn_net_send_all(req->fd, body, len);
  }

  pudn_buf_free(&out);

  return rc;
}

int32_t pudn_http_begin_stream(const pudn_http_request *req, const char *type) {
  pudn_buf out = { NULL, 0u, 0u, 0 };

  pudn_buf_printf(&out, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nConnection: close\r\n"
                        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n", type);

  if (req->origin[0] != '\0') {
    pudn_buf_printf(&out, "Access-Control-Allow-Origin: %s\r\nVary: Origin\r\n", req->origin);
  }

  pudn_buf_text(&out, "\r\n");

  int32_t rc = out.failed ? PUDN_PLAYER_ERR_OOM : pudn_net_send_all(req->fd, out.data, out.len);

  pudn_buf_free(&out);

  return rc;
}

int32_t pudn_http_respond_error(const pudn_http_request *req, int32_t status) {
  char json[96];
  int len = snprintf(json, sizeof(json), "{\"error\":\"%s\"}", reason_for(status));

  return pudn_http_respond(req, status, "application/json", json, (size_t)len);
}

/*
 * One RFC 9110 byte range. Returns 0 without a usable range, 1 on a valid one,
 * and -1 when it cannot be satisfied or lists several ranges (CVE-2011-3192).
 */
static int parse_range(const pudn_http_request *req, uint64_t total, uint64_t *start, uint64_t *end) {
  char value[128];
  char *stop = NULL;
  int32_t count = pudn_http_header(req, "Range", value, sizeof(value));

  if (count == 0) {
    return 0;
  }

  if (count > 1 || strncasecmp(value, "bytes=", 6u) != 0 || strchr(value, ',') != NULL || total == 0u) {
    return -1;
  }

  const char *p = value + 6;

  if (*p == '-') {
    if (!isdigit((unsigned char)p[1])) {
      return -1;
    }

    unsigned long long suffix = strtoull(p + 1, &stop, 10);

    if (*stop != '\0' || suffix == 0u) {
      return -1;
    }

    *start = suffix >= total ? 0u : total - suffix;
    *end = total - 1u;

    return 1;
  }

  if (!isdigit((unsigned char)*p)) {
    return -1;
  }

  unsigned long long first = strtoull(p, &stop, 10);

  if (*stop != '-' || first >= total) {
    return -1;
  }

  p = stop + 1;
  unsigned long long last = total - 1u;

  if (*p != '\0') {
    if (!isdigit((unsigned char)*p)) {
      return -1;
    }

    last = strtoull(p, &stop, 10);

    if (*stop != '\0' || last < first) {
      return -1;
    }

    if (last >= total) {
      last = total - 1u;
    }
  }

  *start = first;
  *end = last;

  return 1;
}

/*
 * NAME
 *      pudn_http_find_file - resolve a URL path to one file of an object
 *
 * DESCRIPTION
 *      Matches the bundled path exactly, or a bare file name when only one file
 *      carries it. An empty path selects the primary media file.
 */
int32_t pudn_http_find_file(const pudn_stream_ctx *ctx, const char *path, pudn_bundle_file *out) {
  uint32_t count = pudn_stream_file_count(ctx);
  pudn_bundle_file f;
  uint32_t hits = 0u;

  if (path[0] == '\0') {
    for (uint32_t i = 0u; i < count; ++i) {
      (void)pudn_stream_get_file(ctx, i, &f);

      if (i == 0u || f.kind == PUDN_MEDIA_VIDEO || f.kind == PUDN_MEDIA_AUDIO) {
        *out = f;
      }

      if (f.kind == PUDN_MEDIA_VIDEO || f.kind == PUDN_MEDIA_AUDIO) {
        break;
      }
    }

    return count > 0u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG;
  }

  for (uint32_t i = 0u; i < count; ++i) {
    (void)pudn_stream_get_file(ctx, i, &f);

    if (strcmp(f.rel_path, path) == 0) {
      *out = f;

      return PUDN_PLAYER_OK;
    }

    const char *slash = strrchr(f.rel_path, '/');

    if (slash != NULL && strcmp(slash + 1, path) == 0) {
      *out = f;
      ++hits;
    }
  }

  return hits == 1u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG;
}

static void put_disposition(pudn_buf *buf, const char *rel_path) {
  const char *slash = strrchr(rel_path, '/');
  const char *name = slash != NULL ? slash + 1 : rel_path;

  pudn_buf_text(buf, "Content-Disposition: attachment; filename=\"");

  for (const char *p = name; *p != '\0'; ++p) {
    char c = (unsigned char)*p < 0x20u || (unsigned char)*p >= 0x7Fu || *p == '"' || *p == '\\' ? '_' : *p;

    pudn_buf_put(buf, &c, 1u);
  }

  pudn_buf_text(buf, "\"; filename*=UTF-8''");
  pudn_percent_encode(buf, name, 0);
  pudn_buf_text(buf, "\r\n");
}

#define PDF_TYPE "application/pdf"
#define MIME_NAME_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.+-"

/*
 * The publisher chooses the type, so only types that cannot run script may
 * open in place. A list such as "video/mp4,text/html" is read as its last
 * entry by browsers, so media names must hold nothing but name characters.
 */
static int opens_in_place(const char *type) {
  static const char *const EXACT[] = { PDF_TYPE, "application/json", "text/plain", "text/plain; charset=utf-8", "text/vtt", "text/vtt; charset=utf-8" };
  static const char *const FAMILY[] = { "video/", "audio/", "image/" };

  for (size_t i = 0u; i < sizeof(EXACT) / sizeof(EXACT[0]); ++i) {
    if (strcasecmp(type, EXACT[i]) == 0) {
      return 1;
    }
  }

  for (size_t i = 0u; i < sizeof(FAMILY) / sizeof(FAMILY[0]); ++i) {
    size_t len = strlen(FAMILY[i]);

    if (strncasecmp(type, FAMILY[i], len) == 0) {
      const char *name = type + len;

      return name[strspn(name, MIME_NAME_CHARS)] == '\0' && strncasecmp(name, "svg", 3u) != 0;
    }
  }

  return 0;
}

/*
 * NAME
 *      pudn_http_send_range - deliver one bundled file with range support
 *
 * SYNOPSIS
 *      int32_t pudn_http_send_range(const pudn_http_request *req,
 *                                   pudn_range_reader_fn read, void *user,
 *                                   const pudn_bundle_file *file,
 *                                   int32_t attachment);
 *
 * DESCRIPTION
 *      Types that could run script are always sent as a download, whatever
 *      attachment says. The reader must return only bytes that passed SHA-256 verification. The first
 *      slice is read before the status line goes out, so an unavailable block
 *      is reported as 502 instead of a truncated success. If a later block
 *      fails the connection is cut short of Content-Length.
 */
int32_t pudn_http_send_range(
  const pudn_http_request *req,
  pudn_range_reader_fn read,
  void *user,
  const pudn_bundle_file *file,
  int32_t attachment
) {
  uint64_t start = 0u;
  uint64_t end = file->length > 0u ? file->length - 1u : 0u;
  pudn_buf head = { NULL, 0u, 0u, 0 };
  int range = parse_range(req, file->length, &start, &end);

  if (range < 0) {
    put_head(&head, req, 416, NULL, 0u);
    pudn_buf_printf(&head, "Content-Range: bytes */%llu\r\n\r\n", (unsigned long long)file->length);

    int32_t sent = head.failed ? PUDN_PLAYER_ERR_OOM : pudn_net_send_all(req->fd, head.data, head.len);

    pudn_buf_free(&head);

    return sent;
  }

  uint64_t left = file->length > 0u ? end - start + 1u : 0u;

  put_head(&head, req, range == 1 ? 206 : 200, file->mime_type, left);
  pudn_buf_text(&head, "Accept-Ranges: bytes\r\n");

  if (range == 1) {
    pudn_buf_printf(&head, "Content-Range: bytes %llu-%llu/%llu\r\n",
                    (unsigned long long)start, (unsigned long long)end, (unsigned long long)file->length);
  }

  /* Browsers refuse to show a PDF inside a sandbox, and it cannot reach this origin */
  if (strcasecmp(file->mime_type, PDF_TYPE) != 0) {
    pudn_buf_text(&head, "Content-Security-Policy: sandbox\r\n");
  }

  if (attachment || !opens_in_place(file->mime_type)) {
    put_disposition(&head, file->rel_path);
  }

  pudn_buf_text(&head, "\r\n");

  if (pudn_player_dev_mode()) {
    fprintf(stderr, "[DEV][HTTP] %s %s -> %d (bytes=%llu-%llu/%llu)\n", req->method, req->path, range == 1 ? 206 : 200,
            (unsigned long long)start, (unsigned long long)end, (unsigned long long)file->length);
  }

  int32_t rc = head.failed ? PUDN_PLAYER_ERR_OOM : PUDN_PLAYER_OK;

  if (rc == PUDN_PLAYER_OK && (left == 0u || strcmp(req->method, "HEAD") == 0)) {
    rc = pudn_net_send_all(req->fd, head.data, head.len);
    left = 0u;
  }

  uint8_t *slice = left > 0u ? (uint8_t *)malloc(PUDN_HTTP_STREAM_SLICE_BYTES) : NULL;

  if (left > 0u && slice == NULL) {
    rc = PUDN_PLAYER_ERR_OOM;
  }

  int head_sent = 0;
  uint64_t cursor = file->offset + start;

  while (rc == PUDN_PLAYER_OK && left > 0u) {
    size_t want = left < PUDN_HTTP_STREAM_SLICE_BYTES ? (size_t)left : PUDN_HTTP_STREAM_SLICE_BYTES;

    rc = read(user, cursor, want, slice);

    if (rc != PUDN_PLAYER_OK) {
      if (!head_sent) {
        (void)pudn_http_respond_error(req, 502);
      }

      break;
    }

    if (!head_sent) {
      rc = pudn_net_send_all(req->fd, head.data, head.len);
      head_sent = 1;
    }

    if (rc == PUDN_PLAYER_OK) {
      rc = pudn_net_send_all(req->fd, slice, want);
    }

    cursor += want;
    left -= want;
  }

  free(slice);
  pudn_buf_free(&head);

  return rc;
}

static int32_t read_from_stream(void *user, uint64_t offset, size_t len, uint8_t *out) {
  size_t got = 0u;
  int32_t rc = pudn_stream_read_range((pudn_stream_ctx *)user, offset, len, out, &got);

  return rc == PUDN_PLAYER_OK && got != len ? PUDN_PLAYER_ERR_IO : rc;
}

int32_t pudn_http_send_file(
  const pudn_http_request *req,
  pudn_stream_ctx *ctx,
  const pudn_bundle_file *file,
  int32_t attachment
) {
  return pudn_http_send_range(req, read_from_stream, ctx, file, attachment);
}
