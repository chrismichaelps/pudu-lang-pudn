/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Sending from anyone to anyone. A drop is one invitation or one call: it has a
 * meeting place, which both ends derive from the same secret and find as they
 * find an object, and guests, one for every conversation held there. A contact
 * is somebody met before, with a standing place on either side.
 *
 * Three files: drop.c keeps the lists, talk.c speaks with a guest, courier.c
 * goes to the places of others. The drop lock guards every field below and is
 * taken before the session lock.
 */
#ifndef PUDN_SDK_DROP_H
#define PUDN_SDK_DROP_H

#include "engine.h"
#include "circle.h"
#include "invite.h"

#define DROP_MOST_ITEMS 32u
#define DROP_MOST_GUESTS 16u        /* Kept to look at; the oldest that ended make room */
#define DROP_MOST_TALKS 48u         /* At once in one session */
#define DROP_MOST_LIVE 256u
#define DROP_MOST_CONTACTS 128u
#define DROP_NAME_BYTES 65u
#define DROP_NOTE_BYTES 4001u
#define DROP_FOREVER UINT32_MAX

typedef enum { WAY_GIVE = 0, WAY_TAKE = 1, WAY_MEET = 2 } drop_way;
typedef enum { DROP_WAITING = 0, DROP_CALLING, DROP_DONE, DROP_DECLINED, DROP_FAILED, DROP_EXPIRED, DROP_CLOSED } drop_state;
typedef enum { GUEST_GREETING = 0, GUEST_ASKING, GUEST_WAITING, GUEST_MOVING, GUEST_PASSED, GUEST_DELIVERED, GUEST_DECLINED, GUEST_FAILED } guest_state;
typedef enum { ANSWER_NONE = 0, ANSWER_YES, ANSWER_NO } guest_answer;

typedef struct {
  char name[256];
  char object[PUDN_SDK_ID_BYTES];   /* Ours, once there is one */
  uint64_t bytes;
  uint32_t files;
  char seal[65];                    /* Binds the offer to the link that follows */
} drop_item;

typedef struct sdk_guest {
  struct sdk_guest *next;
  char id[PUDN_SDK_ID_BYTES];
  guest_state state;
  guest_answer answer;              /* What the person here decided */
  int remember;
  char *folder;                     /* Where the person here wants it, or NULL */
  char check[7];                    /* Both ends show the same digits when nobody is in between */
  char name[DROP_NAME_BYTES];
  char contact[PUDN_SDK_ID_BYTES];  /* Set once both decided to remember */
  char *note;
  drop_item *items;
  uint32_t item_count;
  uint64_t moved;                   /* Bytes the taker has so far */
  char error[96];
} sdk_guest;

typedef struct sdk_drop {
  struct sdk_drop *next;
  uint32_t refs;
  pudn_session *session;
  char id[PUDN_SDK_ID_BYTES];
  int hosts;                        /* We wait at the place, or else we call there */
  drop_way way;                     /* What we do */
  drop_state state;
  char code[SDK_CODE_BYTES];        /* Empty when the place belongs to a contact */
  char contact[PUDN_SDK_ID_BYTES];
  sdk_object *place;
  char (*objects)[PUDN_SDK_ID_BYTES];
  uint32_t object_count;
  char *note;
  char *folder;
  uint32_t uses;                    /* Left */
  uint64_t expires;                 /* Milliseconds since 1970, 0 for never */
  int take_all;                     /* Without asking the person here */
  uint64_t most_bytes;              /* What take_all is good for, 0 for any size */
  int confirm;                      /* Ask the person here before showing what there is */
  int remember;
  sdk_guest *guests;                /* Newest first */
  uint32_t dials;
  sdk_circle *circle;               /* Who is there, when this is a circle */
  struct sdk_drop *inbox;           /* Where the devices of our circle call us */
  char inside[PUDN_SDK_ID_BYTES];   /* The circle this is the inbox of */
  char device[PUDN_SDK_ID_BYTES];   /* The device of a circle this calls */
  int talking;                      /* A caller speaks with one guest only */
  char error[96];
  uint32_t turn;                    /* Rises when the keeper changes the circle code */
  char gone[PUDN_SDK_ID_BYTES];     /* The device the keeper is removing */
  char again[CIRCLE_ADDRESS_BYTES]; /* The new link, told to the members who stay */
  char follow[CIRCLE_ADDRESS_BYTES]; /* The new link a member was told */
} sdk_drop;

typedef struct sdk_contact {
  struct sdk_contact *next;
  char id[PUDN_SDK_ID_BYTES];
  char name[DROP_NAME_BYTES];
  char pair[65];                    /* Known to the two of us only */
  int hosted;                       /* Which of the two standing places is ours */
  int trusted;                      /* Takes what they send without asking */
  char relays[PUDN_URI_MAX_RELAYS][PUDN_NET_ENDPOINT_BYTES]; /* Where they can be met */
  uint32_t relay_count;
  char lent[PUDN_URI_MAX_RELAYS][PUDN_NET_ENDPOINT_BYTES];   /* Where we can be, besides our own */
  uint32_t lent_count;
  uint32_t lent_told;               /* One bit for each that somebody else named */
} sdk_contact;

struct sdk_drops {
  pthread_mutex_t lock;
  pthread_mutex_t save_lock;        /* Taken before the other, or an older list could be written over a newer one */
  sdk_drop *list;
  sdk_contact *contacts;
  char name[DROP_NAME_BYTES];       /* What others are told */
  char kind[CIRCLE_KIND_BYTES];     /* What this device is */
  uint32_t talks;
  uint32_t stays;                   /* Lines to and from circles */
  uint32_t dials;
  int dirty;
};

typedef enum { TALK_PASSED = 0, TALK_DECLINED, TALK_REFUSED, TALK_BROKEN } talk_end;

/* drop.c */
uint64_t drop_wall_ms(void);
void drop_release(sdk_drop *d);
int drop_is_live(const sdk_drop *d);

/* Takes over an address of a peer. Returns 1, or 0 when it is longer than the address of a peer or relay may be */
int drop_copy_way(char out[PUDN_NET_ENDPOINT_BYTES], const char *address);
const char *drop_way_name(drop_way way);
/* How the other devices of a circle see this one */
int drop_self(const sdk_drop *circle, sdk_device *out);
/* All with the lock held */
sdk_drop *drop_at_place(sdk_drops *all, const char *root_hex);
sdk_contact *drop_contact(sdk_drops *all, const char *id);
sdk_guest *drop_guest(sdk_drop *d);
void drop_end(sdk_drop *d, drop_state state, const char *error);
int drop_remember(sdk_drop *d, sdk_guest *g, const char pair[65], const pudn_parsed_uri *theirs, const pudn_parsed_uri *lent, uint32_t lent_told);
/* A member leaves the old circle link for the one the keeper just gave */
int drop_follow(sdk_drop *d);

/* talk.c */
talk_end sdk_talk_call(sdk_drop *d, pudn_secure_conn *conn, int relayed);

#endif /* PUDN_SDK_DROP_H */
