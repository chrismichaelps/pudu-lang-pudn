/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What one person tells another so that their devices can meet: a code to read
 * out, or a link that carries the code and the ways to reach whoever made it.
 */
#ifndef PUDN_SDK_INVITE_H
#define PUDN_SDK_INVITE_H

#include "pudn_format.h"
#include "pudn_player.h"

#define SDK_CODE_SHORT 12u          /* To read out: 55 random bits and a check symbol */
#define SDK_CODE_LONG 26u           /* For what stays open: 125 bits and a check symbol */
#define SDK_CODE_BYTES (SDK_CODE_LONG + 1u)

typedef struct {
  char code[SDK_CODE_BYTES];
  pudn_parsed_uri hints;            /* Only its name, peers and relays */
  uint64_t at;                      /* The number of the newest notice of a channel when the link was made */
  int circle;                       /* It leads to a circle of devices */
} sdk_invite;

int32_t sdk_invite_make(int stays_open, char code[SDK_CODE_BYTES]);
/* Takes a code as people write it, or any text that holds a link */
int32_t sdk_invite_read(const char *text, sdk_invite *out);
/* The meeting place both ends derive. Slow on purpose, so a short code cannot be searched for. */
int32_t sdk_invite_root(const char *code, char root_hex[65]);
int32_t sdk_invite_link(const char *code, const pudn_parsed_uri *hints, pudn_buf *out);
/* The items behind the mark of a link, read into the hints, and the other way */
void sdk_invite_items(const char *text, sdk_invite *out);
void sdk_invite_hints(const pudn_parsed_uri *hints, const char *sep, pudn_buf *out);
void sdk_invite_show(const char *code, char out[SDK_CODE_BYTES + 8u]);

#endif /* PUDN_SDK_INVITE_H */
