/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The PUDN protocol as its specification states it, written a second time for
 * the laboratory. What a program under test sends is judged by this, and this
 * can send what no honest program would.
 */
#ifndef LAB_WIRE_H
#define LAB_WIRE_H

#include "json.h"

#define WIRE_ID "pudn:obj:v1:sha256-v1:"
#define WIRE_BLOCK_MOST (4u << 20)
#define WIRE_BLOCKS 65536u
#define WIRE_FILES 512u
#define WIRE_HELLO 72u
#define WIRE_HEAD 10u
#define WIRE_TAG 16u
#define WIRE_PART 12288u
#define WIRE_JOIN 37u
#define WIRE_ENDPOINT 256u

typedef enum { KIND_HAVE = 1, KIND_GETB, KIND_BLOCK, KIND_PEX, KIND_REG, KIND_BYE, KIND_DESC, KIND_MAP, KIND_DROP, KIND_NOTE } frame_kind;
#define CAP_SEALED 1u
#define CAP_PACKED 2u
#define CAP_PEX 8u
#define CAP_MAP 32u
#define CAPS_PLAIN (CAP_SEALED | CAP_PEX | CAP_MAP)

/* Links */
typedef struct {
  char root[65];
  char meta[65];
  char name[256];
  char peers[8][WIRE_ENDPOINT];
  char relays[4][WIRE_ENDPOINT];
  char webs[4][WIRE_ENDPOINT];
  uint32_t peer_count;
  uint32_t relay_count;
  uint32_t web_count;
} wire_link;
int link_read(const char *text, wire_link *out, char why[160]);
void link_write(lab_text *out, const wire_link *link);
/* The port of an endpoint, 0 for one that is no endpoint */
uint16_t endpoint_port(const char *endpoint);

/* Objects */
typedef struct {
  uint64_t offset;
  uint32_t length;
  char digest[65];
} wire_block;
typedef struct {
  char root[65];
  char meta[65];
  char name[256];
  uint64_t size;
  uint32_t block_size;
  uint32_t count;
  int is_signed;             /* A signed descriptor is taken only when its signature fits */
  wire_block *blocks;
  lab_text descriptor;
  uint8_t *data;
} wire_object;
/* One file. The data stays the caller's until object_free, which frees it. */
void object_make(wire_object *out, const char *name, uint8_t *data, uint64_t size, uint32_t block_size);
/* Checks everything the specification asks of a descriptor */
int object_read(wire_object *out, const char *text, size_t len, char why[160]);
void object_free(wire_object *object);
void object_link(const wire_object *object, wire_link *out);
int object_find(const wire_object *object, const char *digest);
void merkle_root(const wire_block *blocks, uint32_t count, char out[65]);

/* Sessions */
typedef struct {
  int fd;
  uint32_t caps;             /* Those both sides offer */
  uint64_t sent;
  uint64_t got;
  uint8_t tx[32];
  uint8_t rx[32];
  uint8_t hello[WIRE_HELLO]; /* What the other side said first */
} wire_session;

/* What is wrong with a greeting on purpose; zeros for an honest one */
typedef struct {
  const char *magic;
  int bad_proof;
  int zero_key;
} wire_spoil;

void session_link_key(const char *root, uint8_t out[32]);
/* The first message of a caller, for the secret given */
void session_hello(const char *root, const uint8_t secret[32], uint32_t caps, const uint8_t *client_hello, const wire_spoil *spoil, uint8_t out[WIRE_HELLO]);
int session_keys(const char *root, const uint8_t secret[32], const uint8_t client[WIRE_HELLO], const uint8_t server[WIRE_HELLO], int is_client, wire_session *out);
int session_call(wire_session *out, int fd, const char *root, uint32_t caps, const wire_spoil *spoil, uint64_t deadline);
int session_answer(wire_session *out, int fd, const char *root, uint32_t caps, uint64_t deadline);
/* The bytes of the next frame; plain is the length it claims */
void session_seal(wire_session *session, uint8_t kind, uint8_t flags, uint32_t plain, const void *body, size_t len, lab_text *out);
int session_send(wire_session *session, frame_kind kind, const void *body, size_t len, uint64_t deadline);
/* Returns the kind, or -1 when the session is over or the frame breaks a rule */
int session_receive(wire_session *session, lab_text *body, uint64_t deadline);
int wire_unpack(const uint8_t *data, size_t len, uint32_t plain, lab_text *out);
/* Asks and checks: -1 when it fails; the block or descriptor is in out */
int session_descriptor(wire_session *session, const wire_link *link, wire_object *out, uint64_t deadline, char why[160]);
int session_block(wire_session *session, const char *digest, lab_text *out, uint64_t deadline);
/* Downloads everything from one peer and compares every block. 0 for a whole object. */
int session_fetch(uint16_t port, const wire_link *link, lab_text *out, uint64_t deadline, char why[160]);

/* Meeting */
void relay_meeting(const char *root, uint8_t out[32]);
void relay_join(char role, const uint8_t id[32], uint8_t out[WIRE_JOIN]);
#define DIRECTORY_HEAD 45u
#define DIRECTORY_FIND 800u
#define DIRECTORY_ANNOUNCE 88u
#define DIRECTORY_REPLY 1200u
void directory_key(const uint8_t meeting[32], uint8_t out[32]);
void directory_head(uint8_t *out, char kind, const uint8_t transaction[8], const uint8_t sender[32]);
void directory_find(uint8_t out[DIRECTORY_FIND], const uint8_t transaction[8], const uint8_t sender[32], const uint8_t key[32]);
void directory_announce(uint8_t out[DIRECTORY_ANNOUNCE], const uint8_t transaction[8], const uint8_t sender[32], const uint8_t key[32], const uint8_t token[8], uint8_t kind, uint16_t port);
void directory_address(uint8_t out[18], const uint8_t ip[4], uint16_t port);
typedef struct {
  uint16_t seen_port;
  uint8_t token[8];
  uint32_t records;
  uint32_t nodes;
  uint16_t record_ports[16];
} directory_reply;
int directory_read_reply(const uint8_t *data, size_t len, directory_reply *out);
void lan_announcement(const char *root, uint16_t peer, uint16_t http, lab_text *out);

/* Sending: two people's devices that meet at the place of a code */
#define DROP_CODE_SHORT 12u
#define DROP_CODE_LONG 26u
#define DROP_ID 17u
typedef struct {
  char code[DROP_CODE_LONG + 1u];
  char name[256];
  char peers[8][WIRE_ENDPOINT];
  char relays[4][WIRE_ENDPOINT];
  uint32_t peer_count;
  uint32_t relay_count;
  int circle;
} drop_invite;
int drop_read(const char *text, drop_invite *out);
/* A code of the long form, from the numbers of an experiment */
void drop_code(lab_random *random, char out[DROP_CODE_LONG + 1u]);
void drop_place(const char *code, char out[65]);
void drop_device(const char *code, char out[DROP_ID]);
void drop_commit(const char *number, char out[65]);
void drop_seal(const char *root, const char *meta, char out[65]);
void drop_check(const uint8_t caller_key[32], const uint8_t host_key[32], const char *caller, const char *host, char out[7]);
/* One message in pieces, or raw bytes that need not be one */
int drop_say(wire_session *session, const char *text, size_t len, uint64_t deadline);
/* NULL when the line ends, stays silent, or holds no message */
json *drop_hear(wire_session *session, uint64_t deadline);
/* Greets as the one who came; false_number shows another number than the one it promised */
int drop_greet(wire_session *session, const char *way, const char *name, int false_number, char check[7], uint64_t deadline);

/* Channels: a link that stays while what it leads to changes */
#define NOTICE_MARK 16u
#define NOTICE_NUMBER 33u              /* Where things are in a notice */
#define NOTICE_ROOT 57u
#define NOTICE_META 89u
#define NOTICE_LEAST 199u
#define NOTICE_MOST 518u
#define NOTICE_IS_CURRENT 1u
#define NOTICE_IS_WITHDRAWN 2u
#define NOTICE_IS_ENDED 3u
typedef struct {
  uint8_t kind;
  uint64_t number;
  char root[65];
  char meta[65];
} wire_notice;
/* Where those who have this link meet. -1 when it is no link of a channel. */
int channel_place(const char *link, char out[65]);
int notice_look(const uint8_t *data, size_t len, wire_notice *out);
/* Shows a notice, or none, and hears the best one of the other side. -1 without an answer. */
int channel_show(wire_session *session, lab_random *random, const uint8_t *notice, size_t len, lab_text *out, uint64_t deadline);

/* Runs the published examples. Each finding goes to the caller. status: 1 fits, 0 does not, -1 not judged here */
typedef void (*vector_finding)(void *context, const char *name, int status, const char *detail);
int vectors_check(const char *path, vector_finding tell, void *context, char why[160]);

#endif
