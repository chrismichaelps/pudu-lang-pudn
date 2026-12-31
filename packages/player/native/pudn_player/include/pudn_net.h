/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Shared socket layer: endpoint parsing, bounded connects over IPv4, IPv6, and
 * DNS names, and whole-buffer send and receive that never raise SIGPIPE.
 */
#ifndef PUDN_NET_H
#define PUDN_NET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_NET_HOST_BYTES 80u
#define PUDN_NET_ENDPOINT_BYTES 96u
#define PUDN_NET_CONNECT_TIMEOUT_MS 3000

typedef struct {
  char host[PUDN_NET_HOST_BYTES]; /* IPv6 literals are stored without brackets */
  uint16_t port;
} pudn_endpoint;

int32_t pudn_endpoint_parse(const char *text, pudn_endpoint *out);
void pudn_endpoint_format(const pudn_endpoint *ep, char out[PUDN_NET_ENDPOINT_BYTES]);
int32_t pudn_net_connect(const char *host, uint16_t port, int32_t timeout_ms);

/* The same, but only to addresses on the internet, whatever the name leads to */
int32_t pudn_net_connect_public(const char *host, uint16_t port, int32_t timeout_ms);
int32_t pudn_net_listen_any(uint16_t port, uint16_t *bound_port);
int32_t pudn_net_is_local(const char *host);

/* How far an address reaches, narrowest last; IPv4 is given as ::ffff:a.b.c.d */
typedef enum { PUDN_SCOPE_NONE = 0, PUDN_SCOPE_PUBLIC, PUDN_SCOPE_PRIVATE, PUDN_SCOPE_MACHINE } pudn_net_scope;

/* Reads an address, not a name */
int32_t pudn_net_ip(const char *host, uint8_t ip[16]);
pudn_net_scope pudn_net_scope_of(const uint8_t ip[16]);
int32_t pudn_net_may_share(const char *with, const char *what);
int32_t pudn_net_may_dial(const char *told_by, const char *what);
int32_t pudn_net_lan_address(char out[PUDN_NET_HOST_BYTES]);
int32_t pudn_net_address(int32_t fd, int32_t remote, pudn_endpoint *out);
void pudn_net_no_sigpipe(int32_t fd);

/* Called on this thread before each small chunk is moved; may sleep to hold a rate */
typedef void (*pudn_net_pacer_fn)(void *user, int32_t sending, size_t bytes);

void pudn_net_set_pacer(pudn_net_pacer_fn pacer, void *user);

/* Returns nonzero to end a receive early */
typedef int32_t (*pudn_net_stop_fn)(void *user);

void pudn_net_set_deadline(uint32_t wait_ms, pudn_net_stop_fn stop, void *user);
int32_t pudn_net_is_expired(void);
uint32_t pudn_net_wait_ms(size_t bytes);

/* Tighten the deadline for one step, then hand back what this returned */
uint64_t pudn_net_shorten_deadline(uint32_t wait_ms);
void pudn_net_restore_deadline(uint64_t until_ms);
int32_t pudn_net_send_all(int32_t fd, const void *buf, size_t len);
int32_t pudn_net_recv_all(int32_t fd, void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_NET_H */
