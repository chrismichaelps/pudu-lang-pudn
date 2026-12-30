/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The devices of a circle. One device keeps the circle and tells everybody who
 * is there; whoever wants to send calls the other device itself, so nothing
 * that is sent passes through the one that keeps the circle.
 */
#ifndef PUDN_SDK_CIRCLE_H
#define PUDN_SDK_CIRCLE_H

#include "engine.h"
#include "invite.h"

#define CIRCLE_MOST_DEVICES 32u     /* With the one that keeps it */
#define CIRCLE_NAME_BYTES 65u
#define CIRCLE_KIND_BYTES 12u
#define CIRCLE_ADDRESS_BYTES 1024u
#define CIRCLE_MARK_BYTES 5u

typedef struct {
  char id[PUDN_SDK_ID_BYTES];       /* Made from the address, and held by the line that told it first */
  char name[CIRCLE_NAME_BYTES];
  char kind[CIRCLE_KIND_BYTES];
  char address[CIRCLE_ADDRESS_BYTES]; /* A link to a place that lasts as long as this visit */
} sdk_device;

typedef struct {
  sdk_device devices[CIRCLE_MOST_DEVICES]; /* Without this one */
  uint32_t count;
  uint32_t version;                 /* Another one after each change */
  uint32_t unreachable;             /* Others that nothing leads to from here */
  int here;                         /* The line to the circle stands */
} sdk_circle;

/* All with the lock of the drops held */
const char *circle_kind(const char *text);
void circle_id(const char *code, char id[PUDN_SDK_ID_BYTES]);
int circle_make(const char *name, const char *kind, const sdk_invite *address, sdk_device *out);
int circle_add(sdk_circle *c, const sdk_device *device);
void circle_remove(sdk_circle *c, const char *id);
void circle_replace(sdk_circle *c, const sdk_device *devices, uint32_t count, uint32_t unreachable);
const sdk_device *circle_find(const sdk_circle *c, const char *id);
/*
 * What to show beside a name that several have: the start of the id, which is
 * the same on every screen. Empty when nobody else has the name. It helps to
 * pick, and proves nothing; only the check digits do.
 */
void circle_mark(const sdk_circle *c, const sdk_device *self, const sdk_device *of, char mark[CIRCLE_MARK_BYTES]);
/* With the address, for other devices */
void circle_put(pudn_buf *b, const sdk_device *device);
/* With the id and the mark, for a screen */
void circle_show(pudn_buf *b, const sdk_circle *c, const sdk_device *self);

#endif /* PUDN_SDK_CIRCLE_H */
