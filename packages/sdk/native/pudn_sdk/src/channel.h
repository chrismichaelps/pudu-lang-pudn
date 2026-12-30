/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * A link that stays while what it leads to changes. A channel is a key; its
 * owner signs notices that name the current object, and everybody who follows
 * it keeps the best notice and passes it on. So the owner may be away, and
 * nobody can bring back an older one to who has seen a newer one.
 *
 * The channels lock guards every field below and is taken before the session
 * lock, as the drop lock is. Neither of the two is taken inside the other.
 */
#ifndef PUDN_SDK_CHANNEL_H
#define PUDN_SDK_CHANNEL_H

#include "engine.h"
#include "invite.h"
#include "notice.h"

#define CHANNEL_MARK_BYTES 16u
#define CHANNEL_FRAME_BYTES (CHANNEL_MARK_BYTES + NOTICE_MOST_BYTES)
#define CHANNEL_MOST 128u

typedef struct sdk_channel {
  struct sdk_channel *next;
  uint32_t refs;
  pudn_session *session;
  char key[65];
  int owns;
  uint8_t seed[32];                 /* Only when it is ours */
  char label[NOTICE_MOST_LABEL + 1u];
  uint32_t lifetime;                /* Seconds that a notice of ours lasts */
  sdk_object *place;
  uint8_t mark[CHANNEL_MARK_BYTES]; /* Tells us apart from ourselves at this place, and nowhere else */
  pudn_parsed_uri hints;            /* The ways its link named */
  uint8_t bytes[NOTICE_MOST_BYTES]; /* The best notice so far, as it was signed */
  size_t len;                       /* 0 before there is one */
  notice now;
  uint64_t floor;                   /* The link knew of this number, so lower ones are old */
  int conflict;                     /* The owner signed two with one number */
  int get;                          /* Take what is current without asking */
  uint64_t most_bytes;              /* What that is good for, 0 for any size */
  char *folder;
  int fetch;                        /* The person asked for this one */
  int unsettled;                    /* What the notice says is not done here yet */
  char object[PUDN_SDK_ID_BYTES];   /* Where the current one is here */
  int brought;                      /* It is here only because of this channel */
  int stopped;                      /* We paused it, so we may let it go on */
  char pending[PUDN_SDK_ID_BYTES];  /* To be named as soon as it is ready */
  int pending_brought;
  uint64_t checked;                 /* When somebody last confirmed it, in seconds since 1970 */
  uint64_t check_at;
  uint32_t dials;
  char error[96];
} sdk_channel;

struct sdk_channels {
  pthread_mutex_t lock;
  pthread_mutex_t settle_lock;      /* Taken before all others, while things are done as a notice says */
  pthread_mutex_t save_lock;        /* Taken before the other, by who writes to the disk */
  sdk_channel *list;
  uint32_t dials;
  int dirty;
};

/* Reads a link into its key, the number it knows and the ways it names */
int32_t sdk_channel_link_read(const char *text, char key[65], sdk_invite *hints);

#endif /* PUDN_SDK_CHANNEL_H */
