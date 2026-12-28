/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Asks the home router to pass one port through to this machine, TCP and UDP
 * alike, and takes the request back when closed.
 */
#ifndef PUDN_SDK_ROUTER_H
#define PUDN_SDK_ROUTER_H

#include <stdint.h>

/* Where routers are asked; NULL uses this network's own */
typedef struct {
  const char *gateway;              /* host:port of the port mapping service */
  const char *search;               /* host:port that device searches go to */
} router_places;

typedef struct sdk_router sdk_router;

int32_t sdk_router_open(uint16_t port, const router_places *places, sdk_router **out);
uint16_t sdk_router_port(sdk_router *r); /* Port seen from outside, or 0 */
void sdk_router_close(sdk_router *r);

#endif /* PUDN_SDK_ROUTER_H */
