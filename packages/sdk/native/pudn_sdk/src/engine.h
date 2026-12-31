/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Private types of the session engine. Layers, lowest first: storage, router,
 * tls, web, directory, rank, queue, object, activity, websocket, tunnel, relay, invite, notice, drop, talk, channel, peer (wire),
 * courier, finder, transfer, persist, gateway, session, manage. Each file calls only down, but every one may note an activity.
 * Lock order: drop lock or channels lock, activity lock, queue lock, session lock, then object lock. None but the activity lock is held
 * during I/O on a socket.
 */
#ifndef PUDN_SDK_ENGINE_H
#define PUDN_SDK_ENGINE_H

#include <pthread.h>
#include <stdatomic.h>
#include "activity.h"
#include "directory.h"
#include "gate.h"
#include "mirror.h"
#include "changes.h"
#include "choice.h"
#include "location.h"
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_net.h"
#include "pudn_sdk.h"
#include "queue.h"
#include "rank.h"
#include "router.h"
#include "web.h"

#define SDK_MAX_PEERS 64u           /* Known peers per object */
#define SDK_MAX_WORKERS 16u         /* Connections per download */
#define SDK_MAX_RUNNING 24u         /* Objects being read or checked at once. The queue counts downloads. */
#define SDK_MAX_HTTP 64u
#define SDK_MAX_RELAYS 8u          /* Our own first, then those lent for single objects */
#define SDK_TICK_MS 250
#define SDK_ANNOUNCE_MS 5000u
#define SDK_SAVE_MS 5000u
#define SDK_CAPS (PUDN_CAP_AEAD | PUDN_CAP_LZ77 | PUDN_CAP_PEX | PUDN_CAP_MAP)
#define SDK_RELAY_RECORD_BYTES 49u  /* Kind, 32-byte meeting id, 16-byte ticket */

/* Where blocks can come from */
typedef enum { PEER_DIRECT = 0, PEER_RELAY = 1, PEER_WEB = 2 } peer_kind;

typedef struct {
  char address[PUDN_URI_SOURCE_BYTES];
  peer_kind kind;
  int active;
  int told;                         /* Somebody else named this relay, so it may lead to the internet only */
  int banned;                       /* Sent bytes that failed verification */
  uint32_t failures;
  uint32_t number;                  /* Counted from 1 within the object, never given twice */
  uint64_t retry_at;
  uint64_t gave_at;                 /* When it last gave a block, 0 for never */
  uint64_t gave_bytes;
  sdk_rank rank;                    /* Seated while a download is connected to it */
} sdk_peer;

typedef struct {
  char digest[65];
  uint32_t block;
} digest_slot;

/* A place where people meet is found as an object is, and holds nothing itself */
typedef enum { PLACE_NONE = 0, PLACE_OURS = 1, PLACE_THEIRS = 2, PLACE_SHARED = 3 } place_kind; /* Shared: we wait there and look for others too */

/* What a person thinks of a file, and of a block the most of those it belongs to */
typedef enum { WANT_NOT = 0, WANT_LATE = 1, WANT_USUAL = 2, WANT_EARLY = 3 } sdk_want;

/* When a finished download stops being shared. 0 is no goal */
typedef struct {
  uint32_t ratio;                   /* Percent of its size that was given to others */
  uint64_t seconds;
} sdk_goal;

typedef struct sdk_drops sdk_drops;
typedef struct sdk_channels sdk_channels;

typedef struct sdk_object {
  struct sdk_object *next;          /* Guarded by the session lock */
  uint32_t refs;                    /* Guarded by the session lock */
  pudn_session *session;
  char id[PUDN_SDK_ID_BYTES];
  uint32_t work;                    /* Its number in reports, counted from 1 */

  pthread_mutex_t lock;
  pthread_cond_t changed;
  int32_t state;
  int paused;
  int hold;                         /* Pause once it is known what it holds */
  int yields;                       /* The runner is to stop and to stand in line again */
  int checks;                       /* Every block is to be read again */
  char *moves_to;                   /* The folder its files are to go to, or NULL */
  int removed;
  place_kind place;                 /* What it is never changes, only theirs becomes shared */
  uint32_t lent;                    /* One bit for every relay it may be met at besides our own */
  char terms[65];                   /* What the person here agreed to, empty when nobody was asked */
  int told;                         /* Its link came from somebody else and not from the person here */
  int moving;                       /* The runner took a wish to move and is at it */
  int runner_live;
  int rerun;                        /* Work arrived while the runner was busy */
  char error[160];
  pudn_parsed_uri link;             /* What was asked for, or what was published */
  char name[256];

  /* Set once under the lock, then immutable until the object is freed */
  pudn_descriptor *desc;
  char *json;
  size_t json_len;
  digest_slot *index;

  char *path;                       /* Finished content: a file or a folder */
  char *part;                       /* Unfinished content, NULL once complete */
  char *download_dir;
  int owned;                        /* Content was downloaded by this session */
  int sign;
  int32_t location;                 /* A pudn_location */
  uint32_t cleaned;                 /* Files whose place the edits leave out */
  uint32_t unchecked;
  sdk_edits *edits;                 /* Set with the descriptor, what others get instead of some bytes */
  uint32_t block_size;
  uint8_t *have;
  uint8_t *in_flight;               /* How many workers asked for each block */
  uint64_t *asked_at;               /* When each block was last asked for */
  uint8_t *want;                    /* A sdk_want for each block */
  uint8_t *ranks;                   /* And for each file */
  sdk_choice *choice;               /* Follows have, want and in_flight, see sdk_object_sort */
  uint32_t done_blocks;
  uint64_t done_bytes;
  uint64_t hashed_bytes;            /* Read so far while hashing or checking */

  sdk_turn turn;                    /* Guarded by the queue */
  char label[64];
  int64_t added_at;                 /* In seconds since 1970, 0 when not known */
  int64_t finished_at;
  uint64_t shared_ms;
  sdk_goal goal;                    /* Used when has_goal is set, otherwise that of the session */
  int has_goal;
  int goal_met;                     /* It is not asked again after a person let it go on */
  uint64_t limit[2];                /* As in the session, and guarded by its pace_lock */
  uint64_t pace_next[2];

  sdk_peer *peers;                  /* Moves when it grows, so nobody keeps a pointer into it without the lock */
  uint32_t peer_room;
  uint32_t peer_count;
  uint32_t peer_numbers;
  pudn_secure_conn *ready;          /* Greeted while resolving, for the first worker to go on with */
  sdk_peer ready_peer;
  uint32_t workers;
  uint64_t ranked_at;               /* When its sources were last compared */
  uint32_t cursor;                  /* First block a reader is waiting for */
  uint64_t cursor_at;               /* When it last asked, 0 for never */
  uint64_t cursor_since;            /* When it first asked for this block */

  uint8_t look_key[DIRECTORY_KEY_BYTES];
  int has_key;
  int was_offered;
  uint16_t offered_port;
  uint64_t look_at;                 /* When to ask the directory again */
  uint64_t look_wait;

  uint64_t downloaded, uploaded;
  uint64_t last_down, last_up;
  uint64_t down_rate, up_rate;

  uint64_t told_print;              /* What was told of it last, guarded by the lock of the changes */
  uint64_t changed_at;
} sdk_object;

/* This machine's address on its network. Asking the system is slow beside writing a link, so an answer serves for a while */
typedef struct {
  pthread_mutex_t lock;
  char host[PUDN_NET_HOST_BYTES];
  int known;
  uint64_t asked_at;                /* 0 for never */
} sdk_own_host;

/* One consumer of object bytes, remembering the last block it verified */
typedef struct {
  sdk_object *object;
  uint8_t *data;
  uint32_t block;
  int valid;
} sdk_reader;

struct pudn_session {
  pthread_mutex_t lock;
  pthread_cond_t idle;
  sdk_object *objects;
  uint32_t object_count;
  sdk_object *places;               /* Not objects of the user, but found in the same way */
  sdk_drops *drops;
  sdk_channels *channels;
  uint32_t threads;                 /* Detached threads still running */
  uint32_t running;                 /* Objects holding a run slot */
  sdk_queue queue;
  sdk_goal goal;                    /* For downloads without one of their own, guarded by pace_lock */
  _Atomic int stopping;
  _Atomic int stop_requested;
  _Atomic int dirty;
  sdk_gate gate;                    /* Those who called and are being answered */
  sdk_mirror mirror;                /* Tells when a relay leads us to ourselves */
  _Atomic uint32_t http;
  _Atomic uint32_t works;           /* How many numbers for reports are given */
  _Atomic uint32_t callers;
  sdk_activity *activity;
  sdk_changes changes;
  sdk_own_host own_host;

  char *state_dir;
  char *download_dir;
  int lock_fd;
  int peer_fd;
  int gateway_fd;
  uint16_t peer_port;
  uint16_t gateway_port;
  int no_discovery;
  int local_only;
  char advertise[PUDN_NET_ENDPOINT_BYTES];
  char relays[SDK_MAX_RELAYS][PUDN_NET_ENDPOINT_BYTES]; /* Where this session can be met; an entry never changes */
  uint32_t own_relays;
  _Atomic uint32_t relay_count;
  _Atomic int relay_told[SDK_MAX_RELAYS]; /* Somebody else named it, so it may lead to the internet only */
  uint32_t attended;                /* How many of them have a thread */
  sdk_directory *directory;         /* NULL when finding peers is off */
  sdk_router *router;
  char token[PUDN_SDK_TOKEN_BYTES];
  char stream_token[PUDN_SDK_TOKEN_BYTES];
  pthread_mutex_t save_lock;
  pthread_mutex_t pace_lock;
  uint64_t limit[2];                /* Bytes per second: download, upload */
  uint64_t pace_next[2];            /* When the next byte may move, in microseconds */
};

/* Blocks fetched ahead of a reader, and how long its interest lasts */
#define SDK_READ_AHEAD_BYTES (8u * 1024u * 1024u)
#define SDK_READ_AHEAD_BLOCKS 8u
#define SDK_INTEREST_MS 10000u

/* storage.c */
uint64_t sdk_now_ms(void);
uint64_t sdk_pace_book(uint64_t *free_at, uint64_t rate, uint64_t now, size_t bytes);
int sdk_pace_is_settled(uint64_t free_at, uint64_t now);
int32_t sdk_random(uint8_t *out, size_t len);
uint32_t sdk_by_chance(uint32_t below);
int32_t sdk_random_hex(char *out, size_t digits);
char *sdk_join(const char *a, const char *b);
char *sdk_strdup(const char *text);
int sdk_is_single_file(const pudn_descriptor *desc);
int32_t sdk_make_folder(const char *path);
int32_t sdk_storage_read(const pudn_descriptor *desc, const char *root, const sdk_edits *edits, uint32_t block, uint8_t *out);
int32_t sdk_storage_write(const pudn_descriptor *desc, const char *root, uint32_t block, const uint8_t *data);
int32_t sdk_storage_prepare(const pudn_descriptor *desc, const char *root);
int32_t sdk_storage_check(const pudn_descriptor *desc, const char *root);
int32_t sdk_storage_sync(const pudn_descriptor *desc, const char *root);
int32_t sdk_storage_delete(const pudn_descriptor *desc, const char *root);
/* Copies the files to a new place. Nothing stays there when it fails, or when stops returns 1. */
int32_t sdk_storage_copy(const pudn_descriptor *desc, const char *from, const char *to, int32_t (*stops)(void *user), void *user);
int32_t sdk_storage_reserve(const pudn_descriptor *desc, const char *folder, const char *name, char **path, char **part);

/* object.c */
sdk_object *sdk_object_new(pudn_session *s);
void sdk_object_free(sdk_object *o);
sdk_object *sdk_object_find(pudn_session *s, const char *id);
void sdk_object_retain(sdk_object *o);
void sdk_object_release(sdk_object *o);
sdk_object **sdk_object_snapshot(pudn_session *s, uint32_t *count);
/* The objects and the places, places first */
sdk_object **sdk_object_meetings(pudn_session *s, uint32_t *count);
sdk_object *sdk_place_open(pudn_session *s, const char *root_hex, place_kind kind);
void sdk_place_close(sdk_object *place);
/* From now on we also wait at the place that we look for */
void sdk_place_share(sdk_object *place);
/* Whoever is met at the one may be met at the other */
void sdk_object_share_ways(sdk_object *from, sdk_object *to);
int sdk_object_meets_at(sdk_object *o, uint32_t relay);
void sdk_object_lend(sdk_object *o, const char *relay, int told);
void sdk_object_ways(sdk_object *o, pudn_parsed_uri *link);
void sdk_object_snapshot_free(sdk_object **list, uint32_t count);
int32_t sdk_object_set_descriptor(sdk_object *o, pudn_descriptor *desc, char *json, size_t len);
void sdk_object_set_state(sdk_object *o, int32_t state, const char *error);
int sdk_object_stopped(sdk_object *o);
int sdk_object_is_ready(sdk_object *o);
int sdk_object_is_offered(sdk_object *o);
uint32_t sdk_object_read_ahead(const sdk_object *o);
void sdk_object_select(sdk_object *o, const uint32_t *files, uint32_t count);
/* The same with a sdk_want for the listed files only; none listed means all */
void sdk_object_want(sdk_object *o, const uint32_t *files, uint32_t count, sdk_want want);
/* Digits of a sdk_want for each file, and the blocks that are wanted, as they were kept. The first may be NULL. */
void sdk_object_restore_wants(sdk_object *o, const char *ranks, const uint8_t *flags);
int sdk_object_mark(sdk_object *o, uint32_t block, int have);
/* Under the lock of the object, after have, want or in_flight of a block changed */
void sdk_object_sort(sdk_object *o, uint32_t block);
int32_t sdk_object_find_block(const sdk_object *o, const char *digest, uint32_t *block);
int32_t sdk_object_read_block(sdk_object *o, uint32_t block, uint8_t *out);
int32_t sdk_reader_read(void *user, uint64_t offset, size_t len, uint8_t *out);
void sdk_reader_free(sdk_reader *reader);
void sdk_object_add_peer(sdk_object *o, const char *address, peer_kind kind);
char *sdk_object_place(sdk_object *o); /* The caller frees it */
void sdk_object_stream(const sdk_object *o, pudn_buf *url);
void sdk_object_put(pudn_buf *buf, sdk_object *o); /* As JSON, for whoever shows it */
void sdk_object_info(sdk_object *o, pudn_object_info *out);
void sdk_object_add_hints(sdk_object *o, const pudn_parsed_uri *link);
/* The same for places that somebody else named */
void sdk_object_add_told(sdk_object *o, const pudn_parsed_uri *link);
int sdk_relay_is_ours(pudn_session *s, const char *relay);
/* Text of others, fit to be shown: valid, short, and without anything that commands a screen */
void sdk_text_clean(char *out, size_t cap, const char *text, int lines);
/* One value for what an offer says, compared later with what really comes */
void sdk_terms(const char *name, uint64_t bytes, uint32_t files, char out[65]);
/*
 * Follow a link that somebody else sent and the person here agreed to. An object
 * that is here already stays as its owner left it, and one that is known to be
 * something else is refused with PUDN_SDK_ERR_INTEGRITY.
 */
int32_t sdk_session_take(pudn_session *s, const pudn_parsed_uri *link, const char *folder, const char terms[65], char out_id[PUDN_SDK_ID_BYTES]);
int32_t sdk_object_link(sdk_object *o, pudn_buf *out);

/* peer.c */
int32_t sdk_peer_dial(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn);
int32_t sdk_peer_descriptor(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn, char **json, size_t *len);
int32_t sdk_peer_map(sdk_object *o, pudn_secure_conn *conn, uint8_t *map, size_t cap);
/* The two halves of it, for a question that goes out between others */
int32_t sdk_peer_ask_map(sdk_object *o, pudn_secure_conn *conn);
void sdk_peer_read_map(const uint8_t *bits, size_t len, uint8_t *map, size_t cap);
int32_t sdk_peer_greet(sdk_object *o, pudn_secure_conn *conn, peer_kind kind);
int32_t sdk_peer_hear(sdk_object *o, pudn_secure_conn *conn, peer_kind kind, uint8_t *map, size_t cap);
void sdk_peer_serve(pudn_session *s, int fd, int relayed, sdk_pass pass);
void *sdk_peer_listen_main(void *arg);
void *sdk_peer_discover_main(void *arg);
int sdk_peer_attend(pudn_session *s);
void sdk_peer_announce(pudn_session *s);
/* A pacer whose user is an object */
void sdk_peer_pace(void *object, int32_t sending, size_t bytes);

/* relay.c */
int32_t sdk_relay_meeting_id(const char *root_hex, uint8_t out[32]);
int32_t sdk_relay_directory_key(const char *root_hex, uint8_t out[DIRECTORY_KEY_BYTES]);
int32_t sdk_relay_join(const char *relay, char role, const uint8_t id[32], int public_only);

/* drop.c */
int32_t sdk_drops_open(pudn_session *s);
void sdk_drops_close(pudn_session *s);
void sdk_drops_tick(pudn_session *s);

/* talk.c */
void sdk_talk_host(pudn_session *s, pudn_secure_conn *conn, int relayed, sdk_pass pass, const char *hello, size_t len);

/* channel.c */
#define SDK_CHANNEL_ANSWER_BYTES 534u
int32_t sdk_channels_open(pudn_session *s);
void sdk_channels_close(pudn_session *s);
void sdk_channels_tick(pudn_session *s);
size_t sdk_channel_answer(pudn_session *s, const char *root_hex, const uint8_t *shown, size_t len, uint8_t out[SDK_CHANNEL_ANSWER_BYTES]);

/* courier.c */
int sdk_way_claim(sdk_object *place, uint64_t now, uint32_t *slot);
void sdk_way_finish(sdk_object *place, uint32_t slot, int reached, uint64_t most);
void sdk_courier_tick(pudn_session *s, uint64_t now);

/* finder.c */
int32_t sdk_finder_open(pudn_session *s, const char *entries);
void sdk_finder_close(pudn_session *s);
void sdk_finder_save(pudn_session *s);
void sdk_finder_meet(pudn_session *s, const pudn_parsed_uri *link, int told);

/* transfer.c */
void sdk_transfer_start(sdk_object *o);
/* Reads all blocks again, or takes the files to a folder. They are done also while the object is paused. */
void sdk_transfer_check(sdk_object *o);
int32_t sdk_transfer_move(sdk_object *o, const char *folder);

/* persist.c */
int32_t sdk_persist_save(pudn_session *s);
int32_t sdk_persist_add(sdk_object *o);
int32_t sdk_persist_load(pudn_session *s);
int32_t sdk_persist_secret(pudn_session *s, const char *name, char out[PUDN_SDK_TOKEN_BYTES]);
int32_t sdk_persist_descriptor(sdk_object *o);
int32_t sdk_persist_edits(const sdk_object *o);
void sdk_persist_forget(sdk_object *o);

/* manage.c */
const char *sdk_want_name(uint8_t want);

/* gateway.c */
void *sdk_gateway_main(void *arg);

/* session.c */
int sdk_session_spawn(pudn_session *s, void *(*entry)(void *), void *arg);
void sdk_session_thread_done(pudn_session *s);
/* Let a paused object, or one that stopped with an error, go on */
void sdk_session_wake(sdk_object *o);
/* For one object, or for all of them together when it is NULL */
void sdk_session_limit(pudn_session *s, sdk_object *o, uint64_t download, uint64_t upload);

#endif /* PUDN_SDK_ENGINE_H */
