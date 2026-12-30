/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The way a page reaches a relay, for programs: a WebSocket inside TLS. It
 * passes proxies and firewalls that let nothing else through.
 */
#ifndef PUDN_SDK_TUNNEL_H
#define PUDN_SDK_TUNNEL_H

#include <stdint.h>
#include "pudn_net.h"

/* Port 443 speaks TLS, as it does for pages; an address in digits has no certificate to check */
int sdk_tunnel_leads_to(const pudn_endpoint *ep);
/* Returns an ordinary socket whose bytes come out at the other end, or an error code */
int32_t sdk_tunnel_open(const pudn_endpoint *ep, int public_only);

#endif /* PUDN_SDK_TUNNEL_H */
