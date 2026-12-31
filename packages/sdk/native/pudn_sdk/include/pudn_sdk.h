/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * PUDN session engine: shares, downloads, streams, and seeds any number of
 * objects from one process, one peer port, and one local HTTP gateway.
 */
#ifndef PUDN_SDK_H
#define PUDN_SDK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_SDK_VERSION "0.1.0"
#define PUDN_SDK_ABI_VERSION 11
#define PUDN_SDK_ID_BYTES 17u      /* 16 hex digits and a NUL */
#define PUDN_SDK_TOKEN_BYTES 65u   /* 64 hex digits and a NUL */
#define PUDN_SDK_MAX_OBJECTS 16384u
#define PUDN_SDK_DEFAULT_PEER_PORT 47700u
#define PUDN_SDK_DEFAULT_GATEWAY_PORT 47780u
#define PUDN_SDK_DEFAULT_RELAY_PORT 47790u

/* Error codes match libpudn_player and extend it */
#define PUDN_SDK_OK 0
#define PUDN_SDK_ERR_ARG (-1)
#define PUDN_SDK_ERR_IO (-2)
#define PUDN_SDK_ERR_INTEGRITY (-3)
#define PUDN_SDK_ERR_NET (-4)
#define PUDN_SDK_ERR_OOM (-5)
#define PUDN_SDK_ERR_CANCELLED (-6)
#define PUDN_SDK_ERR_NOT_FOUND (-7)
#define PUDN_SDK_ERR_BUSY (-8)     /* Another process owns the state folder */
#define PUDN_SDK_ERR_LIMIT (-9)

typedef enum {
  PUDN_STATE_QUEUED = 0,
  PUDN_STATE_HASHING = 1,
  PUDN_STATE_RESOLVING = 2,   /* Looking for a peer that has the descriptor */
  PUDN_STATE_DOWNLOADING = 3,
  PUDN_STATE_VERIFYING = 4,
  PUDN_STATE_SEEDING = 5,
  PUDN_STATE_PAUSED = 6,
  PUDN_STATE_ERROR = 7,
  PUDN_STATE_PARTIAL = 8,     /* Every selected file is complete, others are not */
  PUDN_STATE_MOVING = 9       /* Its files are on the way to another folder */
} pudn_object_state;

typedef struct pudn_session pudn_session;

/*
 * Whether photos and films keep the place they were taken at. The files on
 * disk never change, only what others get. TRY lets a file that could not be
 * checked go as it is and counts it; with REMOVE the object stops instead.
 */
typedef enum {
  PUDN_LOCATION_KEEP = 0,
  PUDN_LOCATION_REMOVE = 1,
  PUDN_LOCATION_TRY = 2
} pudn_location;

typedef struct {
  const char *state_dir;     /* Required; created with mode 0700 */
  const char *download_dir;  /* Required; default folder for new downloads */
  uint16_t peer_port;        /* 0 picks a free port */
  uint16_t gateway_port;     /* 0 picks a free port */
  int32_t no_discovery;      /* 1 announces nothing: no LAN multicast, directory, or router */
  int32_t local_only;        /* 1 accepts peers from this machine only */
  const char *advertise;     /* host:port to put in links, or NULL */
  const char *relay;         /* host:port of up to 4 relays to be reachable through, between commas, or NULL */
  uint64_t download_limit;   /* Bytes per second, 0 for unlimited */
  uint64_t upload_limit;
  const char *directory;     /* Entry points as host:port, separated by commas, or NULL */
} pudn_session_options;

/*
 * What a new object does. A download that is HELD finds out what it holds and
 * then pauses, so that a person can choose its files and folder first.
 */
typedef enum {
  PUDN_ADD_STARTED = 0,
  PUDN_ADD_PAUSED = 1,
  PUDN_ADD_HELD = 2
} pudn_add_start;

typedef struct {
  const char *name;          /* Overrides the published name */
  uint32_t block_size;       /* 0 chooses automatically */
  int32_t sign;              /* 1 signs with this session's publisher key */
  const char *download_dir;  /* NULL uses the session default */
  int32_t paused;            /* A pudn_add_start */
  int32_t location;          /* A pudn_location, for a path */
} pudn_add_options;

typedef struct {
  char id[PUDN_SDK_ID_BYTES];
  int32_t state;
  int32_t is_signed;
  char object_id[160];
  char name[256];
  char error[160];
  char publisher_key[65];
  uint64_t total_bytes;
  uint64_t done_bytes;
  uint32_t block_count;
  uint32_t done_blocks;
  uint32_t file_count;
  uint32_t peers_known;
  uint32_t peers_active;
  uint64_t down_rate;        /* Bytes per second */
  uint64_t up_rate;
  uint64_t uploaded_bytes;
  int32_t location;          /* A pudn_location */
  uint32_t cleaned_files;    /* Files that named a place, which was left out */
  uint32_t unchecked_files;  /* Files that may name one */
  char label[64];            /* A word by which a person sorts objects */
  int64_t turn;              /* The lowest downloads first */
  int64_t added_at;          /* In seconds since 1970, 0 when not known */
  int64_t finished_at;
  uint64_t checked_bytes;    /* While verifying */
  uint64_t download_limit;   /* Bytes per second, 0 for none of its own */
  uint64_t upload_limit;
  int32_t has_goal;          /* Its own goal, instead of that of the session */
  int32_t goal_met;          /* It was shared enough and paused */
  uint32_t goal_ratio;       /* Percent */
  uint64_t goal_seconds;
} pudn_object_info;

typedef struct {
  int32_t directory_on;
  uint32_t directory_nodes;  /* Nodes that answered lately */
  int32_t router_open;       /* The router passes a port through to this session */
  char address[96];          /* Where people outside reach it, empty when unknown */
} pudn_network_info;

int32_t pudn_sdk_abi_version(void);
const char *pudn_sdk_error_text(int32_t code);
const char *pudn_state_name(int32_t state);

int32_t pudn_session_open(const pudn_session_options *options, pudn_session **out);
void pudn_session_close(pudn_session *session);
uint16_t pudn_session_peer_port(const pudn_session *session);
uint16_t pudn_session_gateway_port(const pudn_session *session);
const char *pudn_session_token(const pudn_session *session);

/* Each add returns at once; the work continues in the background */
int32_t pudn_session_add_path(pudn_session *session, const char *path, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]);
int32_t pudn_session_add_link(pudn_session *session, const char *link, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]);
int32_t pudn_session_add_descriptor(pudn_session *session, const char *json, size_t len, const pudn_add_options *options, char out_id[PUDN_SDK_ID_BYTES]);

int32_t pudn_session_pause(pudn_session *session, const char *id);
int32_t pudn_session_resume(pudn_session *session, const char *id);
int32_t pudn_session_remove(pudn_session *session, const char *id, int32_t delete_data);

/* Limits below 32768 bytes per second are raised to it; 0 removes the limit */
void pudn_session_set_limits(pudn_session *session, uint64_t download, uint64_t upload);

/* Download only these file indexes; count 0 selects everything */
int32_t pudn_session_select(pudn_session *session, const char *id, const uint32_t *files, uint32_t count);
int32_t pudn_session_add_peer(pudn_session *session, const char *id, const char *endpoint);

/*
 * Name a web address that keeps the same files, here and in the share link. One
 * that ends in a slash is the folder of the object's paths, any other its only
 * file; the descriptor lies beside it with .pudn added to the name.
 */
int32_t pudn_session_add_source(pudn_session *session, const char *id, const char *address);

int32_t pudn_session_list(pudn_session *session, pudn_object_info *out, uint32_t cap, uint32_t *count);
int32_t pudn_session_info(pudn_session *session, const char *id, pudn_object_info *out);
int32_t pudn_session_network(pudn_session *session, pudn_network_info *out);

/* Copies verified bytes, fetching missing blocks first; blocks until ready */
int32_t pudn_session_read(pudn_session *session, const char *id, uint64_t offset, size_t len, uint8_t *out);

/* Strings below are allocated; release them with pudn_sdk_free() */
int32_t pudn_session_share_link(pudn_session *session, const char *id, char **out);
int32_t pudn_session_descriptor(pudn_session *session, const char *id, char **out);
int32_t pudn_session_stream_url(pudn_session *session, const char *id, const char *file, char **out);
int32_t pudn_session_path(pudn_session *session, const char *id, char **out);
int32_t pudn_session_status_json(pudn_session *session, char **out);
int32_t pudn_session_objects_json(pudn_session *session, char **out);

/*
 * The objects that are different since an earlier answer. Begin with since 0 and
 * an empty epoch, and pass back at and epoch of each answer. An answer with
 * fresh set replaces everything told before; one with more set has another part
 * waiting. An object is told again whenever anything in it changed.
 */
int32_t pudn_session_changes_json(pudn_session *session, uint64_t since, const char *epoch, char **out);
int32_t pudn_session_files_json(pudn_session *session, const char *id, char **out);
int32_t pudn_session_object_json(pudn_session *session, const char *id, char **out);

/*
 * What the session did, block by block, for a developer to look at. Begin with
 * since 0 and an empty epoch, and pass back last and epoch of each answer. An
 * answer with fresh set replaces everything told before; one with more set has
 * further reports waiting. It names peers and files, so show it only to the
 * person whose session it is.
 */
int32_t pudn_session_activity_json(pudn_session *session, uint64_t since, const char *epoch, char **out);

/*
 * Sending from one person to another, wherever both are. One waits at a place,
 * the other comes with a code or a link; what is given moves as any object
 * does. The request is a JSON object that depends on the action:
 *
 *   open     way "give" or "take", objects or paths or note, uses (0 for any
 *            number), lifetime in seconds (0 for ever), takeAll, mostBytes,
 *            confirm, remember, downloadDir
 *   call     to (a code or link), and what is given, if anything
 *   send     contacts, and what is given
 *   answer   guest, accept, remember, downloadDir
 *   close    drop
 *   contact  contact, name, trusted
 *   forget   contact
 *   name     name
 *
 * pudn_session_drops_json() tells all drops with their guests, and all contacts.
 * Both hold secrets of the person whose session it is.
 */
int32_t pudn_session_drop(pudn_session *session, const char *action, const char *request, char **out);
int32_t pudn_session_drops_json(pudn_session *session, char **out);

/*
 * A channel is a link that stays while what it leads to changes. It is named
 * by a key, and only who holds the key says what is current. Everybody who
 * follows it passes the newest word on, so the owner may be away; what an
 * owner says is good for a time only, then it shows as stale. The request is a
 * JSON object that depends on the action:
 *
 *   open      name, object or path, lifetime in seconds of what is said, and
 *             secret to go on with a key that was kept elsewhere
 *   publish   channel, object or path, name, lifetime
 *   withdraw  channel; nothing is current until the next is published
 *   end       channel; for good, also when the key was stolen
 *   secret    channel; the key itself, to be kept in a safe place
 *   follow    link, get (take what is current, unless false), mostBytes,
 *             downloadDir
 *   change    channel, get, mostBytes, downloadDir
 *   fetch     channel; take the current one this once
 *   check     channel; look for news now
 *   forget    channel, and loseKey for one of ours that has not ended
 *
 * pudn_session_channels_json() tells all channels, without their keys.
 */
int32_t pudn_session_channel(pudn_session *session, const char *action, const char *request, char **out);
int32_t pudn_session_channels_json(pudn_session *session, char **out);

/*
 * What a person decides about objects. The request is a JSON object that names
 * the object by its id, except where noted, and depends on the action:
 *
 *   limits   download and upload in bytes per second, 0 for none
 *   goal     ratio in percent and seconds, 0 for none: a finished download that
 *            was shared so much, or so long, pauses. With usual true it follows
 *            the goal of the session, which is set without an object
 *   rank     priority "skip", "low", "normal" or "high", and files, a list of
 *            their numbers; without it all files
 *   turn     to "first", "earlier", "later" or "last" in the line of downloads
 *   hurry    start now, whatever waits
 *   check    read every block again, and fetch what is damaged or missing
 *   move     folder, for the files of a download
 *   label    label, empty for none
 *   queue    of the session: most downloads at once, 0 for 24, and patience, the
 *            seconds after which one that receives nothing lets others go first
 *
 * The answer is the object as pudn_session_object_json() tells it, or ok.
 */
int32_t pudn_session_manage(pudn_session *session, const char *action, const char *request, char **out);

/*
 * More about one object than the lists tell: its known sources with what each
 * gave, how much of it is here along its length, how many whole copies the
 * connected sources hold together, and for how long it was shared.
 */
int32_t pudn_session_details_json(pudn_session *session, const char *id, char **out);
void pudn_sdk_free(void *memory);

/* Set by an authorized shutdown request on the gateway */
int32_t pudn_session_stop_requested(const pudn_session *session);

/* Who a session or a relay deals with */
typedef enum {
  PUDN_REACH_OPEN = 0,          /* Any peer, and lets peers find it */
  PUDN_REACH_QUIET = 1,         /* Any peer, without announcing */
  PUDN_REACH_THIS_MACHINE = 2   /* Peers on this machine only */
} pudn_reach;

/*
 * Relay: lets two peers behind NAT meet, and pages through a WebSocket on the
 * same port; it only sees encrypted frames. Unless
 * quiet it is also an entry point of the directory, on the same port over UDP.
 * directory lists other entry points, as in pudn_session_options.
 *
 * pudn_relay_secure() adds TLS to the port, which pages served over https need;
 * what does not begin with a TLS greeting is still answered. The files are PEM,
 * the certificate with its chain, and a renewed certificate is taken up within
 * seconds. It returns PUDN_SDK_ERR_IO for files that cannot be used, and an
 * error on systems other than Linux.
 *
 * pudn_relay_limit() caps what the relay carries, in bytes per second, for
 * everybody together and for each address that downloads through it (each /64 of
 * IPv6), and how many connections one address may hold. A rate of 0 is no limit
 * and 0 connections the usual 32. It may be called at any time.
 *
 * pudn_relay_drain() gives the port up, takes nobody new, sends sharers away to
 * register elsewhere, and waits for open transfers. It returns
 * PUDN_SDK_ERR_BUSY when some were left after wait_ms. Close the relay after.
 *
 * pudn_relay_status_json() counts connections, transfers and bytes, and tells
 * how long the certificate lasts. It names no address and no object. Release
 * the text with pudn_sdk_free().
 *
 * Drain and close belong to one thread; the rest may be called from any.
 *
 * A name on port 443 is reached through TLS and a WebSocket, as pages do.
 */
typedef struct pudn_relay pudn_relay;

int32_t pudn_relay_open(uint16_t port, pudn_reach reach, const char *directory, pudn_relay **out);
int32_t pudn_relay_secure(pudn_relay *relay, const char *certificate, const char *key);
uint16_t pudn_relay_port(const pudn_relay *relay);
void pudn_relay_limit(pudn_relay *relay, uint64_t rate, uint64_t host_rate, uint32_t host_connections);
int32_t pudn_relay_drain(pudn_relay *relay, uint32_t wait_ms);
int32_t pudn_relay_status_json(pudn_relay *relay, char **out);
void pudn_relay_close(pudn_relay *relay);

/*
 * Flat forms, for callers that can pass only scalars, text, and handles.
 * An empty text means not given.
 */
typedef enum {
  PUDN_SOURCE_PATH = 0,
  PUDN_SOURCE_LINK = 1,
  PUDN_SOURCE_DESCRIPTOR = 2
} pudn_source;

int32_t pudn_session_open_flat(
  const char *state_dir,
  const char *download_dir,
  int32_t peer_port,
  int32_t gateway_port,
  int32_t reach,
  const char *advertise,
  const char *relay,
  const char *directory,
  pudn_session **out
);

/* The id is allocated; release it with pudn_sdk_free() */
int32_t pudn_session_add_flat(
  pudn_session *session,
  int32_t source,
  const char *value,
  const char *name,
  int64_t block_size,
  int32_t sign,
  const char *download_dir,
  int32_t paused,
  int32_t location,
  char **out_id
);
int32_t pudn_relay_open_flat(int32_t port, int32_t reach, const char *directory, pudn_relay **out);

/* Reads allocated text without taking it over */
const char *pudn_sdk_text(const char *memory);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_SDK_H */
