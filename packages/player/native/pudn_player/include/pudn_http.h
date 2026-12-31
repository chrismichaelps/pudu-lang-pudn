/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Small HTTP/1.1 server toolkit shared by the player server and the session
 * engine: bounded request reader, header lookup, origin policy, responses, and
 * verified RFC 9110 byte-range delivery.
 */
#ifndef PUDN_HTTP_H
#define PUDN_HTTP_H

#include <stddef.h>
#include <stdint.h>
#include "pudn_player.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_HTTP_MAX_HEAD_BYTES 16384u
#define PUDN_HTTP_MAX_TARGET_BYTES 2048u

typedef struct {
  int32_t fd;
  char method[8];
  char path[PUDN_HTTP_MAX_TARGET_BYTES];  /* Percent-decoded, always starts with a slash */
  char query[PUDN_HTTP_MAX_TARGET_BYTES]; /* Raw text after the question mark */
  char origin[256];                       /* Origin to echo, empty when not allowed */
  char *head;                             /* Raw request line and headers */
  char *body;                             /* NUL-terminated */
  size_t body_len;
} pudn_http_request;

/* Returns 0 on success, an HTTP status to answer with, or -1 on a dead socket */
int32_t pudn_http_read_request(int32_t fd, size_t max_body, pudn_http_request *out);
void pudn_http_request_free(pudn_http_request *req);
int32_t pudn_http_header(const pudn_http_request *req, const char *name, char *out, size_t cap);
int32_t pudn_http_query(const pudn_http_request *req, const char *name, char *out, size_t cap);
int32_t pudn_http_respond(const pudn_http_request *req, int32_t status, const char *type, const void *body, size_t len);

/* Head of a response whose length is not known; the connection ends it */
int32_t pudn_http_begin_stream(const pudn_http_request *req, const char *type);
int32_t pudn_http_respond_error(const pudn_http_request *req, int32_t status);

/* Copy verified object bytes at offset; anything short of len is a failure */
typedef int32_t (*pudn_range_reader_fn)(void *user, uint64_t offset, size_t len, uint8_t *out);

int32_t pudn_http_send_range(const pudn_http_request *req, pudn_range_reader_fn read, void *user, const pudn_bundle_file *file, int32_t attachment);
int32_t pudn_http_send_file(const pudn_http_request *req, pudn_stream_ctx *ctx, const pudn_bundle_file *file, int32_t attachment);
int32_t pudn_accept_should_retry(void);
int32_t pudn_http_find_file(const pudn_stream_ctx *ctx, const char *path, pudn_bundle_file *out);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_HTTP_H */
