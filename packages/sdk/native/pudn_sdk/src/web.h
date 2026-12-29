/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Reads an object's files from an ordinary web server. Nothing it returns is
 * trusted: the caller checks each block and the descriptor as if from a peer.
 */
#ifndef PUDN_SDK_WEB_H
#define PUDN_SDK_WEB_H

#include <stddef.h>
#include <stdint.h>
#include "pudn_format.h"

typedef struct sdk_web sdk_web;

/* nearby allows servers on this machine and its own network */
int32_t sdk_web_open(const char *address, int nearby, sdk_web **out);
void sdk_web_close(sdk_web *w);
int32_t sdk_web_descriptor(sdk_web *w, pudn_buf *out);
/* Start on content bytes from up to to, then take them in order */
int32_t sdk_web_seek(sdk_web *w, const pudn_descriptor *desc, uint64_t from, uint64_t to);
int32_t sdk_web_read(sdk_web *w, uint8_t *out, size_t cap, size_t *got);

#endif /* PUDN_SDK_WEB_H */
