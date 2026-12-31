/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Both ends of the encrypted peer protocol, plus the ways nearby peers find
 * each other: LAN multicast, peer exchange, and a relay.
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "engine.h"

#define PEER_REQUEST_BYTES 2048u
#define PEER_REPLY_WAIT_SEC 20      /* A throttled peer may take this long */
#define PEER_PEX_MAX 16u
#define RELAY_PING_MS 20000u
#define RELAY_RETRY_MS 5000u        /* The longest wait before joining a relay again */
#define RELAY_RETRY_FIRST_MS 500u
#define RELAY_NAP_MS 50

typedef struct {
  pudn_session *session;
  int fd;
  sdk_pass pass;
  uint32_t relay;                   /* Which of the session's relays called */
  uint8_t secret[32];
} peer_job;

/* What one inbound connection has told us */
typedef struct {
  pudn_session *session;
  pudn_secure_conn conn;
  sdk_object *object;               /* Last object it asked about */
  char listed[PUDN_NET_ENDPOINT_BYTES]; /* Where it accepts peers, if anywhere */
  int relayed;
  sdk_pass pass;
  uint32_t caller;                  /* Its number in reports once it took a block of the object, else 0 */
  uint8_t *block;
  size_t block_cap;
} inbound;

/* Token bucket with no burst: each chunk books the next free moment */
static void pace(pudn_session *s, sdk_object *o, int32_t sending, size_t bytes) {
  int way = sending ? 1 : 0;
  uint64_t now = sdk_now_ms() * 1000u;
  uint64_t wait = 0u;

  pthread_mutex_lock(&s->pace_lock);

  uint64_t at = sdk_pace_book(&s->pace_next[way], s->limit[way], now, bytes);
  uint64_t own = o != NULL ? sdk_pace_book(&o->pace_next[way], o->limit[way], now, bytes) : 0u;

  at = at > own ? at : own;
  wait = at > now ? at - now : 0u;
  pthread_mutex_unlock(&s->pace_lock);

  if (wait > 0u && !atomic_load(&s->stopping)) {
    struct timespec ts = { (time_t)(wait / 1000000u), (long)(wait % 1000000u) * 1000L };

    (void)nanosleep(&ts, NULL);
  }
}

void sdk_peer_pace(void *object, int32_t sending, size_t bytes) {
  sdk_object *o = (sdk_object *)object;

  pace(o->session, o, sending, bytes);
}

/* What goes out counts for the object that was asked for last */
static void pace_inbound(void *caller, int32_t sending, size_t bytes) {
  const inbound *in = (const inbound *)caller;

  pace(in->session, in->object, sending, bytes);
}

static void set_reply_wait(int fd) {
  struct timeval tv = { PEER_REPLY_WAIT_SEC, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

static int32_t dial_direct(sdk_object *o, const sdk_peer *peer) {
  pudn_endpoint ep;

  (void)o;

  return pudn_endpoint_parse(peer->address, &ep) == PUDN_PLAYER_OK ? pudn_net_connect(ep.host, ep.port, PUDN_NET_CONNECT_TIMEOUT_MS)
                                                             : PUDN_SDK_ERR_ARG;
}

static int32_t dial_relay(sdk_object *o, const sdk_peer *peer) {
  uint8_t id[32];
  int32_t rc = sdk_relay_meeting_id(o->link.root_hex, id);

  return rc == PUDN_SDK_OK ? sdk_relay_join(peer->address, 'G', id, peer->told) : rc;
}

typedef struct {
  peer_kind kind;
  int32_t (*dial)(sdk_object *o, const sdk_peer *peer);
} dialer;

static const dialer DIALERS[] = { { PEER_DIRECT, dial_direct }, { PEER_RELAY, dial_relay } };

int32_t sdk_peer_dial(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn) {
  int32_t fd = PUDN_SDK_ERR_ARG;

  for (size_t i = 0u; i < sizeof(DIALERS) / sizeof(DIALERS[0]); ++i) {
    if (DIALERS[i].kind == peer->kind) {
      fd = DIALERS[i].dial(o, peer);
    }
  }

  if (fd < 0) {
    return PUDN_SDK_ERR_NET;
  }

  if (pudn_secure_handshake_client(fd, SDK_CAPS, o->link.root_hex, conn) != PUDN_PLAYER_OK) {
    close(fd);

    return PUDN_SDK_ERR_NET;
  }

  set_reply_wait(fd);

  return PUDN_SDK_OK;
}

/* Peers that know block maps also accept root and metadata digest together */
static int32_t send_object(sdk_object *o, pudn_secure_conn *conn, uint8_t kind) {
  char key[129];
  int full = (conn->caps_mask & PUDN_CAP_MAP) != 0u && o->link.meta_hex[0] != '\0';
  int len = snprintf(key, sizeof(key), "%s%s", o->link.root_hex, full ? o->link.meta_hex : "");

  return pudn_secure_send_frame(conn, kind, (const uint8_t *)key, (size_t)len);
}

static int32_t is_stopped(void *object) {
  return sdk_object_stopped((sdk_object *)object);
}

/*
 * NAME
 *      sdk_peer_descriptor - fetch and verify an object's descriptor
 *
 * DESCRIPTION
 *      The greeting is sent along, and its answers are left to be heard next.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK with allocated text, PUDN_SDK_ERR_NOT_FOUND when the
 *      peer does not have it, or PUDN_SDK_ERR_INTEGRITY when it sent one that
 *      does not match the link.
 */
int32_t sdk_peer_descriptor(sdk_object *o, const sdk_peer *peer, pudn_secure_conn *conn, char **json, size_t *len) {
  uint8_t chunk[PUDN_DESC_CHUNK_BYTES + 1u];
  pudn_buf text = { NULL, 0u, 0u, 0 };
  int more = 1;
  int32_t rc = send_object(o, conn, PUDN_WIRE_DESC) == PUDN_PLAYER_OK ? sdk_peer_greet(o, conn, peer->kind) : PUDN_SDK_ERR_NET;

  pudn_net_set_deadline(PUDN_DESC_WAIT_SEC * 1000u, is_stopped, o);

  while (rc == PUDN_SDK_OK && more) {
    uint8_t kind = 0u;
    size_t got = 0u;

    if (pudn_secure_recv_frame(conn, &kind, chunk, sizeof(chunk), &got) != PUDN_PLAYER_OK || kind != PUDN_WIRE_DESC) {
      rc = PUDN_SDK_ERR_NET;
    } else if (got == 0u) {
      rc = PUDN_SDK_ERR_NOT_FOUND;
    } else if (text.len + got > PUDN_MAX_DESC_BYTES || (chunk[0] == 1u && got == 1u)) { /* An empty piece never ends */
      rc = PUDN_SDK_ERR_INTEGRITY;
    } else {
      more = chunk[0] == 1u;
      pudn_buf_put(&text, (const char *)chunk + 1, got - 1u);
      rc = text.failed ? PUDN_SDK_ERR_OOM : PUDN_SDK_OK;
    }
  }

  pudn_net_set_deadline(0u, NULL, NULL);

  if (rc == PUDN_SDK_OK && pudn_verify_descriptor(text.data, text.len, o->link.root_hex, o->link.meta_hex) != PUDN_PLAYER_OK) {
    rc = PUDN_SDK_ERR_INTEGRITY;
  }

  if (rc != PUDN_SDK_OK) {
    pudn_buf_free(&text);

    return rc;
  }

  *json = text.data;
  *len = text.len;

  return PUDN_SDK_OK;
}

void sdk_peer_read_map(const uint8_t *bits, size_t len, uint8_t *map, size_t cap) {
  for (size_t i = 0u; i < cap; ++i) {
    map[i] = i / 8u < len ? (bits[i / 8u] >> (i % 8u)) & 1u : 0u;
  }
}

static int32_t read_map(pudn_secure_conn *conn, uint8_t *map, size_t cap) {
  uint8_t bits[PUDN_PLAYER_MAX_BLOCKS / 8u];
  uint8_t kind = 0u;
  size_t got = 0u;

  if (pudn_secure_recv_frame(conn, &kind, bits, sizeof(bits), &got) != PUDN_PLAYER_OK || kind != PUDN_WIRE_MAP) {
    return PUDN_SDK_ERR_NET;
  }

  sdk_peer_read_map(bits, got, map, cap);

  return PUDN_SDK_OK;
}

int32_t sdk_peer_ask_map(sdk_object *o, pudn_secure_conn *conn) {
  return send_object(o, conn, PUDN_WIRE_MAP) == PUDN_PLAYER_OK ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

/* Fill one byte per block; a peer without maps is assumed to have them all */
int32_t sdk_peer_map(sdk_object *o, pudn_secure_conn *conn, uint8_t *map, size_t cap) {
  if ((conn->caps_mask & PUDN_CAP_MAP) == 0u) {
    memset(map, 1, cap);

    return PUDN_SDK_OK;
  }

  return sdk_peer_ask_map(o, conn) == PUDN_SDK_OK ? read_map(conn, map, cap) : PUDN_SDK_ERR_NET;
}

static void learn_peers(sdk_object *o, char *csv, const char *told_by) {
  uint32_t count = 0u;

  for (char *p = csv; p != NULL && count < PEER_PEX_MAX; ++count) {
    char *comma = strchr(p, ',');
    pudn_endpoint ep;

    if (comma != NULL) {
      *comma = '\0';
    }

    if (pudn_endpoint_parse(p, &ep) == PUDN_PLAYER_OK && pudn_net_may_dial(told_by, ep.host)) {
      sdk_object_add_peer(o, p, PEER_DIRECT);
    }

    p = comma != NULL ? comma + 1 : NULL;
  }
}

/*
 * NAME
 *      sdk_peer_greet, sdk_peer_hear - open a conversation about one object
 *
 * DESCRIPTION
 *      The greeting asks for the block map, tells a direct peer where we
 *      listen, and asks who else it knows. Every question is sent at once and
 *      answered in order, so a distant peer costs one round trip and not three.
 *      Requests may follow the greeting before its answers are heard.
 */
int32_t sdk_peer_greet(sdk_object *o, pudn_secure_conn *conn, peer_kind kind) {
  pudn_endpoint self;
  char text[PUDN_NET_ENDPOINT_BYTES];

  if ((conn->caps_mask & PUDN_CAP_MAP) != 0u && send_object(o, conn, PUDN_WIRE_MAP) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_NET;
  }

  if (kind != PEER_DIRECT) {
    return PUDN_SDK_OK;
  }

  if (pudn_net_address(conn->fd, 0, &self) != PUDN_PLAYER_OK) {
    return PUDN_SDK_ERR_NET;
  }

  self.port = o->session->peer_port;
  pudn_endpoint_format(&self, text);

  return pudn_secure_send_frame(conn, PUDN_WIRE_REG, (const uint8_t *)text, strlen(text)) == PUDN_PLAYER_OK &&
             send_object(o, conn, PUDN_WIRE_PEX) == PUDN_PLAYER_OK
           ? PUDN_SDK_OK
           : PUDN_SDK_ERR_NET;
}

int32_t sdk_peer_hear(sdk_object *o, pudn_secure_conn *conn, peer_kind from, uint8_t *map, size_t cap) {
  uint8_t reply[PEER_REQUEST_BYTES];
  uint8_t kind = 0u;
  size_t got = 0u;
  pudn_endpoint remote;

  if ((conn->caps_mask & PUDN_CAP_MAP) == 0u) {
    memset(map, 1, cap);
  } else if (read_map(conn, map, cap) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_NET;
  }

  if (from != PEER_DIRECT) {
    return PUDN_SDK_OK;
  }

  if (pudn_net_address(conn->fd, 1, &remote) != PUDN_PLAYER_OK ||
      pudn_secure_recv_frame(conn, &kind, reply, sizeof(reply) - 1u, &got) != PUDN_PLAYER_OK || kind != PUDN_WIRE_REG ||
      pudn_secure_recv_frame(conn, &kind, reply, sizeof(reply) - 1u, &got) != PUDN_PLAYER_OK || kind != PUDN_WIRE_PEX) {
    return PUDN_SDK_ERR_NET;
  }

  reply[got] = '\0';

  if (got > 0u) {
    learn_peers(o, (char *)reply, remote.host);
  }

  return PUDN_SDK_OK;
}

/* Whether an object may be served, checked under its lock */
static int is_open(sdk_object *o, const char *root, const char *meta) {
  pthread_mutex_lock(&o->lock);

  int open = o->desc != NULL && !o->paused && !o->removed && o->state != PUDN_STATE_ERROR &&
             (root == NULL || memcmp(o->link.root_hex, root, 64u) == 0) &&
             (meta == NULL || memcmp(o->link.meta_hex, meta, 64u) == 0);

  pthread_mutex_unlock(&o->lock);

  return open;
}

static void focus(inbound *in, sdk_object *o) {
  if (in->object != NULL) {
    if (in->caller != 0u && in->object != o) {
      sdk_activity_note(in->object, ACTIVITY_LEFT, (activity_facts) { .party = in->caller });
      in->caller = 0u;
    }

    sdk_object_release(in->object);
  }

  in->object = o;

  if (o != NULL && in->listed[0] != '\0') {
    sdk_object_add_peer(o, in->listed, PEER_DIRECT);
  }
}

/* Point the connection at the object named by the payload, if it is the proven one and we serve it */
static int select_object(inbound *in, const char *key, size_t len) {
  if ((len != 64u && len != 128u) || !pudn_is_digest_hex(key, 64u) || (len == 128u && !pudn_is_digest_hex(key + 64, 64u)) ||
      memcmp(key, in->conn.root_hex, 64u) != 0) {
    return 0;
  }

  uint32_t count = 0u;
  sdk_object **list = sdk_object_snapshot(in->session, &count);
  sdk_object *found = NULL;

  for (uint32_t i = 0u; i < count && found == NULL; ++i) {
    if (is_open(list[i], key, len == 128u ? key + 64 : NULL)) {
      found = list[i];
      sdk_object_retain(found);
    }
  }

  sdk_object_snapshot_free(list, count);
  focus(in, found);

  return found != NULL;
}

static int32_t answer_reg(inbound *in, const char *text, size_t len) {
  pudn_endpoint claimed, seen;
  uint8_t ack = 1u;

  (void)len;

  /* A peer may only register itself: its port, at the address we see */
  if (!in->relayed && pudn_endpoint_parse(text, &claimed) == PUDN_PLAYER_OK &&
      pudn_net_address(in->conn.fd, 1, &seen) == PUDN_PLAYER_OK) {
    seen.port = claimed.port;
    pudn_endpoint_format(&seen, in->listed);

    if (in->object != NULL) {
      sdk_object_add_peer(in->object, in->listed, PEER_DIRECT);
    }
  }

  return pudn_secure_send_frame(&in->conn, PUDN_WIRE_REG, &ack, 1u);
}

static int32_t answer_pex(inbound *in, const char *key, size_t len) {
  pudn_buf csv = { NULL, 0u, 0u, 0 };
  pudn_endpoint asker, ep;

  if (len > 0u) {
    (void)select_object(in, key, len);
  }

  /* Through a relay we cannot see who asks, so we name nobody */
  if (in->object != NULL && is_open(in->object, NULL, NULL) && !in->relayed && pudn_net_address(in->conn.fd, 1, &asker) == PUDN_PLAYER_OK) {
    sdk_object *o = in->object;
    uint32_t listed = 0u;

    pthread_mutex_lock(&o->lock);

    for (uint32_t i = 0u; i < o->peer_count && listed < PEER_PEX_MAX; ++i) {
      const sdk_peer *p = &o->peers[i];

      if (p->kind == PEER_DIRECT && !p->banned && p->failures == 0u && strcmp(p->address, in->listed) != 0 &&
          pudn_endpoint_parse(p->address, &ep) == PUDN_PLAYER_OK && pudn_net_may_share(asker.host, ep.host)) {
        pudn_buf_printf(&csv, "%s%s", listed++ > 0u ? "," : "", p->address);
      }
    }

    pthread_mutex_unlock(&o->lock);
  }

  int32_t rc = pudn_secure_send_frame(&in->conn, PUDN_WIRE_PEX, (const uint8_t *)csv.data, csv.len);

  pudn_buf_free(&csv);

  return rc;
}

static int32_t answer_descriptor(inbound *in, const char *key, size_t len) {
  uint8_t chunk[PUDN_DESC_CHUNK_BYTES + 1u];

  if (!select_object(in, key, len)) {
    return pudn_secure_send_frame(&in->conn, PUDN_WIRE_DESC, NULL, 0u);
  }

  int32_t rc = PUDN_PLAYER_OK;
  size_t total = in->object->json_len;

  for (size_t at = 0u; rc == PUDN_PLAYER_OK && at < total;) {
    size_t take = total - at < PUDN_DESC_CHUNK_BYTES ? total - at : PUDN_DESC_CHUNK_BYTES;

    memcpy(chunk + 1, in->object->json + at, take);
    at += take;
    chunk[0] = at < total ? 1u : 0u;
    rc = pudn_secure_send_frame(&in->conn, PUDN_WIRE_DESC, chunk, take + 1u);
  }

  return rc;
}

static int32_t answer_map(inbound *in, const char *key, size_t len) {
  uint8_t bits[PUDN_PLAYER_MAX_BLOCKS / 8u];
  size_t bytes = 0u;

  memset(bits, 0, sizeof(bits));

  if (select_object(in, key, len)) {
    sdk_object *o = in->object;

    bytes = ((size_t)o->desc->block_count + 7u) / 8u;
    pthread_mutex_lock(&o->lock);

    for (uint32_t i = 0u; i < o->desc->block_count; ++i) {
      bits[i / 8u] |= (uint8_t)((o->have[i] ? 1u : 0u) << (i % 8u));
    }

    pthread_mutex_unlock(&o->lock);
  }

  return pudn_secure_send_frame(&in->conn, PUDN_WIRE_MAP, bits, bytes);
}

/* A digest from another object is not answered, even when we have the block */
static int holds(const inbound *in, sdk_object *o, const char *digest, uint32_t *block) {
  if (!is_open(o, in->conn.root_hex, NULL) || sdk_object_find_block(o, digest, block) != PUDN_SDK_OK) {
    return 0;
  }

  pthread_mutex_lock(&o->lock);

  int have = o->have[*block];

  pthread_mutex_unlock(&o->lock);

  return have;
}

/* Most requests are for the object already in focus */
static int locate(inbound *in, const char *digest, uint32_t *block) {
  if (in->object != NULL && holds(in, in->object, digest, block)) {
    return 1;
  }

  uint32_t count = 0u;
  sdk_object **list = sdk_object_snapshot(in->session, &count);
  sdk_object *found = NULL;

  for (uint32_t i = 0u; i < count && found == NULL; ++i) {
    if (holds(in, list[i], digest, block)) {
      found = list[i];
      sdk_object_retain(found);
    }
  }

  sdk_object_snapshot_free(list, count);

  if (found != NULL) {
    focus(in, found);
  }

  return found != NULL;
}

static int32_t answer_have(inbound *in, const char *digest, size_t len) {
  uint32_t block = 0u;

  if (len != 64u || !pudn_is_digest_hex(digest, 64u)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  uint8_t flag = locate(in, digest, &block) ? 1u : 0u;

  return pudn_secure_send_frame(&in->conn, PUDN_WIRE_HAVE, &flag, 1u);
}

static int32_t answer_block(inbound *in, const char *digest, size_t len) {
  uint32_t block = 0u;
  size_t size = 0u;

  if (len != 64u || !pudn_is_digest_hex(digest, 64u)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  if (locate(in, digest, &block)) {
    const pudn_descriptor *d = in->object->desc;
    size_t need = (size_t)d->max_block_bytes + 1u;

    if (need > in->block_cap) {
      free(in->block);
      in->block = (uint8_t *)malloc(need);
      in->block_cap = in->block != NULL ? need : 0u;
    }

    if (in->block != NULL && sdk_object_read_block(in->object, block, in->block) == PUDN_SDK_OK) {
      size = (size_t)(d->offsets[block + 1u] - d->offsets[block]);
    }
  }

  int32_t rc = pudn_secure_send_frame(&in->conn, PUDN_WIRE_BLOCK, in->block, size);

  if (rc == PUDN_PLAYER_OK && size > 0u) {
    pthread_mutex_lock(&in->object->lock);
    in->object->uploaded += size;
    pthread_mutex_unlock(&in->object->lock);

    if (in->caller == 0u) {
      in->caller = atomic_fetch_add(&in->session->callers, 1u) + 1u;
      sdk_activity_note(in->object, ACTIVITY_CALLER, (activity_facts) { .party = in->caller });
    }

    sdk_activity_note(in->object, ACTIVITY_SENT, (activity_facts) { .party = in->caller, .index = block, .size = (uint32_t)size });
  }

  return rc;
}

/* The conversation has the line to itself, and nothing follows it */
static int32_t answer_drop(inbound *in, const char *hello, size_t len) {
  sdk_talk_host(in->session, &in->conn, in->relayed, in->pass, hello, len);

  return PUDN_PLAYER_ERR_ARG;
}

/* Only who proved to know the place gets here. A false notice ends the visit. */
static int32_t answer_note(inbound *in, const char *shown, size_t len) {
  uint8_t out[SDK_CHANNEL_ANSWER_BYTES];
  size_t size = sdk_channel_answer(in->session, in->conn.root_hex, (const uint8_t *)shown, len, out);

  return size > 0u ? pudn_secure_send_frame(&in->conn, PUDN_WIRE_NOTE, out, size) : PUDN_PLAYER_ERR_ARG;
}

typedef struct {
  uint8_t kind;
  int32_t (*answer)(inbound *in, const char *payload, size_t len);
} frame_handler;

static const frame_handler FRAME_HANDLERS[] = {
  { PUDN_WIRE_HAVE, answer_have }, { PUDN_WIRE_GETB, answer_block }, { PUDN_WIRE_PEX, answer_pex },
  { PUDN_WIRE_REG, answer_reg }, { PUDN_WIRE_DESC, answer_descriptor }, { PUDN_WIRE_MAP, answer_map },
  { PUDN_WIRE_DROP, answer_drop }, { PUDN_WIRE_NOTE, answer_note }
};

typedef struct {
  pudn_session *session;
  sdk_object **list; /* Taken once a caller has something to prove */
  uint32_t count;
} root_walk;

/* Paused objects are listed too: they give nothing away, and peers notice at once when they resume */
static int32_t next_root(void *user, uint32_t index, char root_hex[65]) {
  root_walk *w = (root_walk *)user;

  if (w->list == NULL) {
    w->list = sdk_object_meetings(w->session, &w->count);
  }

  if (w->list == NULL || index >= w->count) {
    return 0;
  }

  pthread_mutex_lock(&w->list[index]->lock);
  memcpy(root_hex, w->list[index]->link.root_hex, 65u);
  pthread_mutex_unlock(&w->list[index]->lock);

  return 1;
}

static int32_t accept_handshake(pudn_session *s, int fd, pudn_secure_conn *conn) {
  root_walk walk = { s, NULL, 0u };
  int32_t rc = pudn_secure_handshake_server(fd, SDK_CAPS, next_root, &walk, conn);

  sdk_object_snapshot_free(walk.list, walk.count);

  return rc;
}

/* Answer one connection until it closes, idles out, breaks the protocol, or has to make room */
void sdk_peer_serve(pudn_session *s, int fd, int relayed, sdk_pass pass) {
  uint8_t payload[PEER_REQUEST_BYTES];
  inbound in;

  memset(&in, 0, sizeof(in));
  in.session = s;
  in.relayed = relayed;
  in.pass = pass;
  pudn_net_no_sigpipe(fd);

  int32_t rc = accept_handshake(s, fd, &in.conn);

  if (rc == PUDN_PLAYER_OK) {
    sdk_gate_asked(&s->gate, pass, sdk_now_ms());
    rc = relayed && sdk_mirror_meet(&s->mirror, in.conn.rx_key) ? PUDN_PLAYER_ERR_ARG : rc;
    set_reply_wait(fd);
    pudn_net_set_pacer(pace_inbound, &in);
  }

  while (rc == PUDN_PLAYER_OK && !atomic_load(&s->stopping)) {
    uint8_t kind = 0u;
    size_t len = 0u;
    struct pollfd pfd = { fd, POLLIN, 0 };
    int ready = poll(&pfd, 1u, SDK_TICK_MS);

    if (ready == 0 && !atomic_load(&s->stopping)) {
      static const uint32_t IDLE_TICKS = PEER_REPLY_WAIT_SEC * 1000 / SDK_TICK_MS;
      uint32_t waited = 1u;

      while (waited++ < IDLE_TICKS && !atomic_load(&s->stopping) && poll(&pfd, 1u, SDK_TICK_MS) == 0) {
      }

      if (waited > IDLE_TICKS) {
        break;
      }
    }

    if (atomic_load(&s->stopping) || pudn_secure_recv_frame(&in.conn, &kind, payload, sizeof(payload) - 1u, &len) != PUDN_PLAYER_OK) {
      break;
    }

    payload[len] = '\0';
    sdk_gate_asked(&s->gate, pass, sdk_now_ms());
    rc = PUDN_PLAYER_ERR_ARG; /* Goodbye and unknown frames end the session */

    for (size_t i = 0u; i < sizeof(FRAME_HANDLERS) / sizeof(FRAME_HANDLERS[0]); ++i) {
      if (FRAME_HANDLERS[i].kind == kind) {
        rc = FRAME_HANDLERS[i].answer(&in, (const char *)payload, len);
      }
    }
  }

  pudn_net_set_pacer(NULL, NULL);
  focus(&in, NULL);
  free(in.block);
  sdk_gate_leave(&s->gate, pass);
  close(fd);
}

static void *inbound_main(void *arg) {
  peer_job job = *(peer_job *)arg;

  free(arg);
  sdk_peer_serve(job.session, job.fd, 0, job.pass);
  sdk_session_thread_done(job.session);

  return NULL;
}

static void *answer_main(void *arg) {
  peer_job job = *(peer_job *)arg;

  free(arg);

  int32_t fd = sdk_relay_join(job.session->relays[job.relay], 'A', job.secret, atomic_load(&job.session->relay_told[job.relay]));

  if (fd >= 0 && sdk_gate_line(&job.session->gate, job.pass, fd)) {
    sdk_peer_serve(job.session, fd, 1, job.pass);
  } else {
    sdk_gate_leave(&job.session->gate, job.pass);

    if (fd >= 0) {
      close(fd);
    }
  }

  sdk_session_thread_done(job.session);

  return NULL;
}

/* Start an inbound worker; closes fd when there is no place for it. Callers through one relay share an address. */
static void start_inbound(pudn_session *s, void *(*entry)(void *), int fd, uint32_t relay, const uint8_t *secret) {
  peer_job *job = (peer_job *)calloc(1u, sizeof(*job));
  uint8_t address[16];

  sdk_gate_address(fd, address);

  if (secret != NULL) {
    address[0] = 'R';
    address[1] = (uint8_t)relay;
  }

  if (job != NULL) {
    job->session = s;
    job->fd = fd;
    job->relay = relay;
    job->pass = sdk_gate_enter(&s->gate, fd, address, sdk_now_ms());

    if (secret != NULL) {
      memcpy(job->secret, secret, 16u);
    }
  }

  sdk_pass pass = job != NULL ? job->pass : 0u;

  if (pass == 0u || !sdk_session_spawn(s, entry, job)) {
    sdk_gate_leave(&s->gate, pass);
    free(job);

    if (fd >= 0) {
      close(fd);
    }
  }
}

void *sdk_peer_listen_main(void *arg) {
  pudn_session *s = (pudn_session *)arg;

  while (!atomic_load(&s->stopping)) {
    struct pollfd pfd = { s->peer_fd, POLLIN, 0 };

    if (poll(&pfd, 1u, SDK_TICK_MS) <= 0) {
      continue;
    }

    int fd = accept(s->peer_fd, NULL, NULL);

    if (fd >= 0) {
      start_inbound(s, inbound_main, fd, 0u, NULL);
    } else {
      usleep(10000);
    }
  }

  sdk_session_thread_done(s);

  return NULL;
}

static sdk_object *find_by_tag(pudn_session *s, const char *tag) {
  uint32_t count = 0u;
  sdk_object *found = NULL;
  sdk_object **list = sdk_object_meetings(s, &count);

  for (uint32_t i = 0u; i < count && found == NULL; ++i) {
    char own[65];

    if (pudn_lan_tag(list[i]->link.object_id, own) == PUDN_PLAYER_OK && strcmp(own, tag) == 0) {
      found = list[i];
      sdk_object_retain(found);
    }
  }

  sdk_object_snapshot_free(list, count);

  return found;
}

/* Hear other machines on this network announce objects we are missing */
void *sdk_peer_discover_main(void *arg) {
  pudn_session *s = (pudn_session *)arg;
  int32_t fd = -1;

  while (!atomic_load(&s->stopping)) {
    pudn_lan_peer seen;

    if (fd < 0 && (fd = pudn_lan_open_listener(0u)) < 0) {
      usleep(SDK_TICK_MS * 1000);
      continue;
    }

    if (pudn_lan_discover_once(fd, SDK_TICK_MS, &seen) != PUDN_PLAYER_OK || seen.peer_port == 0u) {
      continue;
    }

    sdk_object *o = find_by_tag(s, seen.tag);

    if (o != NULL) {
      char address[PUDN_NET_ENDPOINT_BYTES];

      snprintf(address, sizeof(address), "%s:%u", seen.host, (unsigned)seen.peer_port);
      sdk_object_add_peer(o, address, PEER_DIRECT);
      sdk_directory_contact(s->directory, address, 0);
      sdk_object_release(o);
    }
  }

  if (fd >= 0) {
    close(fd);
  }

  sdk_session_thread_done(s);

  return NULL;
}

void sdk_peer_announce(pudn_session *s) {
  uint32_t count = 0u;
  sdk_object **list = sdk_object_meetings(s, &count);

  for (uint32_t i = 0u; i < count; ++i) {
    if (sdk_object_is_offered(list[i])) {
      (void)pudn_lan_announce(0u, list[i]->link.object_id, s->peer_port, 0u);
    }
  }

  sdk_object_snapshot_free(list, count);
}

#define OFFERS_MOST 512u            /* As many as a relay remembers of one session */

typedef struct {
  uint8_t ids[OFFERS_MOST][32];
  uint32_t count;
} id_set;

static int id_set_has(const id_set *set, const uint8_t *id) {
  for (uint32_t i = 0u; i < set->count; ++i) {
    if (memcmp(set->ids[i], id, 32u) == 0) {
      return 1;
    }
  }

  return 0;
}

static int send_record(int fd, char kind, const uint8_t *id) {
  uint8_t record[33];

  memset(record, 0, sizeof(record));
  record[0] = (uint8_t)kind;

  if (id != NULL) {
    memcpy(record + 1, id, 32u);
  }

  return pudn_net_send_all(fd, record, sizeof(record)) == PUDN_PLAYER_OK;
}

/* Bring the relay's list in line with what is offered now */
static int sync_offers(pudn_session *s, uint32_t relay, int fd, id_set *sent, id_set *now) {
  uint32_t count = 0u;
  int ok = 1;
  sdk_object **list = sdk_object_meetings(s, &count);

  now->count = 0u;

  for (uint32_t i = 0u; i < count && now->count < OFFERS_MOST; ++i) {
    if (sdk_object_is_offered(list[i]) && sdk_object_meets_at(list[i], relay) && sdk_relay_meeting_id(list[i]->link.root_hex, now->ids[now->count]) == PUDN_SDK_OK) {
      now->count++;
    }
  }

  sdk_object_snapshot_free(list, count);

  for (uint32_t i = 0u; ok && i < sent->count; ++i) {
    ok = id_set_has(now, sent->ids[i]) || send_record(fd, '-', sent->ids[i]);
  }

  for (uint32_t i = 0u; ok && i < now->count; ++i) {
    ok = id_set_has(sent, now->ids[i]) || send_record(fd, '+', now->ids[i]);
  }

  memcpy(sent, now, sizeof(*sent));

  return ok;
}

/* Twice as long each time, and by chance up to half less, so that not everybody comes at once */
static uint32_t rejoin_wait(uint32_t *wait) {
  uint32_t now = *wait;

  *wait = now < RELAY_RETRY_MS / 2u ? now * 2u : RELAY_RETRY_MS;

  return now - sdk_by_chance(now / 2u);
}

/* Stay registered at the relay and dial back whoever it sends */
static void *attend_main(void *arg) {
  static const uint8_t NOBODY[32] = { 0 };
  pudn_session *s = ((peer_job *)arg)->session;
  uint32_t relay = ((peer_job *)arg)->relay;

  free(arg);

  id_set *sets = (id_set *)calloc(2u, sizeof(*sets));
  uint32_t wait = RELAY_RETRY_FIRST_MS;

  while (sets != NULL && !atomic_load(&s->stopping)) {
    int32_t fd = sdk_relay_join(s->relays[relay], 'C', NOBODY, atomic_load(&s->relay_told[relay]));
    uint64_t joined = sdk_now_ms();
    uint64_t pinged = joined;

    sets[0].count = 0u;

    while (fd >= 0 && !atomic_load(&s->stopping) && sync_offers(s, relay, fd, &sets[0], &sets[1])) {
      uint8_t record[SDK_RELAY_RECORD_BYTES];
      struct pollfd pfd = { fd, POLLIN, 0 };

      if (poll(&pfd, 1u, SDK_TICK_MS) > 0) {
        if (pudn_net_recv_all(fd, record, sizeof(record)) != PUDN_PLAYER_OK) {
          break;
        }

        if (record[0] == 'D' && id_set_has(&sets[0], record + 1)) {
          start_inbound(s, answer_main, -1, relay, record + 33);
        }
      }

      if (sdk_now_ms() - pinged > RELAY_PING_MS) {
        pinged = sdk_now_ms();

        if (!send_record(fd, 'P', NULL)) {
          break;
        }
      }
    }

    if (fd >= 0) {
      close(fd);
    }

    /* Only a relay that kept us for a while is joined again soon */
    wait = fd >= 0 && sdk_now_ms() - joined > RELAY_RETRY_MS ? RELAY_RETRY_FIRST_MS : wait;

    uint64_t until = sdk_now_ms() + rejoin_wait(&wait);

    while (sdk_now_ms() < until && !atomic_load(&s->stopping)) {
      usleep(RELAY_NAP_MS * 1000);
    }
  }

  free(sets);
  sdk_session_thread_done(s);

  return NULL;
}

/* A thread for every relay that has none yet. Called by one thread at a time. */
int sdk_peer_attend(pudn_session *s) {
  while (s->attended < s->relay_count) {
    peer_job *job = (peer_job *)calloc(1u, sizeof(*job));

    if (job == NULL) {
      return 0;
    }

    job->session = s;
    job->relay = s->attended;

    if (!sdk_session_spawn(s, attend_main, job)) {
      free(job);

      return 0;
    }

    s->attended++;
  }

  return 1;
}
