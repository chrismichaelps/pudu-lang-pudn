/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * TLS from the operating system, found when first needed, so the engine links
 * against nothing and still works where there is none. The serving half exists
 * on Linux only, where relays run.
 */
#ifndef PUDN_SDK_TLS_H
#define PUDN_SDK_TLS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct sdk_tls sdk_tls;

/* fd must have a short read timeout; waiting ends with the thread's deadline */
int32_t sdk_tls_open(int fd, const char *host, sdk_tls **out);
ssize_t sdk_tls_read(sdk_tls *t, void *out, size_t cap);
int32_t sdk_tls_write(sdk_tls *t, const void *data, size_t len);
void sdk_tls_close(sdk_tls *t);

/* The certificate a server shows; one that is renewed on disk is taken up by itself */
typedef struct sdk_tls_identity sdk_tls_identity;

int32_t sdk_tls_identity_open(const char *certificate, const char *key, sdk_tls_identity **out);
void sdk_tls_identity_close(sdk_tls_identity *identity);

/* Answer a client on fd, then carry its bytes to and from an ordinary socket until either side ends */
void sdk_tls_serve(sdk_tls_identity *identity, int fd, int (*open_plain)(void *user), void *user);

#endif /* PUDN_SDK_TLS_H */
