/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Lets a browser page speak a byte protocol, and a program take the way a page
 * takes: opens or accepts a WebSocket and carries its messages to and from an
 * ordinary socket.
 */
#ifndef PUDN_SDK_WEBSOCKET_H
#define PUDN_SDK_WEBSOCKET_H

#include <stdint.h>

/* Which end of the connection this program is */
typedef enum { WS_SERVER = 0, WS_CLIENT = 1 } ws_side;

int32_t sdk_websocket_accept(int fd);
int32_t sdk_websocket_open(int fd, const char *host);
void sdk_websocket_carry(int web, ws_side side, int plain);

#endif /* PUDN_SDK_WEBSOCKET_H */
