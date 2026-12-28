/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Distributed directory: finds who has an object when only its link is known.
 * Every node keeps a share of the records. It knows nothing about sessions or
 * relays; whoever runs one says what to look for through directory_host.
 */
#ifndef PUDN_SDK_DIRECTORY_H
#define PUDN_SDK_DIRECTORY_H

#include <stdint.h>
#include "pudn_net.h"

#define DIRECTORY_KEY_BYTES 32u
#define DIRECTORY_SAVED_NODES 32u

/* What a record says is listening at the address it came from */
typedef enum { PROVIDER_PEER = 0, PROVIDER_RELAY = 1 } provider_kind;

typedef struct {
  uint8_t key[DIRECTORY_KEY_BYTES];
  int offer;                        /* 1 also publishes a record under key */
  provider_kind kind;
  uint16_t port;
} directory_task;

/* Both run on the directory's thread */
typedef struct {
  void *user;
  int (*next)(void *user, uint64_t now, directory_task *task); /* 0 when nothing is due */
  void (*found)(void *user, const uint8_t key[DIRECTORY_KEY_BYTES], provider_kind kind, const char *address);
} directory_host;

typedef struct sdk_directory sdk_directory;

int32_t sdk_directory_open(uint16_t port, int local_only, const directory_host *host, sdk_directory **out);
void sdk_directory_close(sdk_directory *d);
/* Somebody who may know others; kept ones never make room for newer ones */
void sdk_directory_contact(sdk_directory *d, const char *address, int keep);
void sdk_directory_contacts(sdk_directory *d, const char *list, int keep);
uint32_t sdk_directory_nodes(sdk_directory *d);
int sdk_directory_seen_as(sdk_directory *d, char host[PUDN_NET_HOST_BYTES]);
uint32_t sdk_directory_good(sdk_directory *d, char out[][PUDN_NET_ENDPOINT_BYTES], uint32_t cap);

#endif /* PUDN_SDK_DIRECTORY_H */
