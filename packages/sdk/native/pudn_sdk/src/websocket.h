/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Lets a browser page speak a byte protocol: accepts a WebSocket and carries
 * its messages to and from an ordinary socket.
 */
#ifndef PUDN_SDK_WEBSOCKET_H
#define PUDN_SDK_WEBSOCKET_H

#include <stdint.h>

int32_t sdk_websocket_accept(int fd);
void sdk_websocket_carry(int web, int plain);

#endif /* PUDN_SDK_WEBSOCKET_H */
