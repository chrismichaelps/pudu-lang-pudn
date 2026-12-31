/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Holds the engine to the published vectors: every link, descriptor, frame, and
 * meeting name it must accept or refuse.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "engine.h"
#include "channel.h"
#include "circle.h"
#include "invite.h"
#include "pudn_accel.h"

static int g_failed;
static int g_checked;

static void expect(int ok, const char *group, const char *name) {
  ++g_checked;

  if (!ok) {
    ++g_failed;
    printf("  [FAILED] %s: %s\n", group, name);
  }
}

static void hmac(const uint8_t key[32], const uint8_t *message, size_t len, uint8_t out[32]) {
  uint8_t text[64u + 128u];
  uint8_t inner[32];

  for (size_t i = 0u; i < 64u; ++i) {
    text[i] = (uint8_t)((i < 32u ? key[i] : 0u) ^ 0x36u);
  }

  memcpy(text + 64, message, len);
  (void)pudn_accel_sha256_raw(inner, text, 64u + len);

  for (size_t i = 0u; i < 64u; ++i) {
    text[i] ^= 0x36u ^ 0x5Cu;
  }

  memcpy(text + 64, inner, 32u);
  (void)pudn_accel_sha256_raw(out, text, 96u);
}

static size_t from_hex(const char *hex, uint8_t *out, size_t cap) {
  size_t len = strlen(hex) / 2u;

  for (size_t i = 0u; i < len && i < cap; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    out[i] = (uint8_t)byte;
  }

  return len;
}

static int same_list(const pudn_json_doc *doc, const pudn_json_node *parsed, const char *member, const char *base, size_t stride, uint32_t count) {
  const pudn_json_node *list = pudn_json_get(doc, parsed, member);
  uint32_t i = 0u;

  if (list == NULL || list->count != count) {
    return 0;
  }

  for (const pudn_json_node *n = pudn_json_first(doc, list); n != NULL; n = pudn_json_next(doc, n)) {
    if (strcmp(n->text, base + stride * i++) != 0) {
      return 0;
    }
  }

  return 1;
}

static void check_link(const pudn_json_doc *doc, const char *name, const pudn_json_node *n) {
  pudn_parsed_uri link;
  const char *text = pudn_json_str(doc, n, "text");
  const pudn_json_node *want = pudn_json_get(doc, n, "parsed");
  int ok = pudn_uri_parse(text, &link) == PUDN_PLAYER_OK;

  expect(ok && strcmp(link.root_hex, pudn_json_str(doc, want, "root")) == 0 && strcmp(link.meta_hex, pudn_json_str(doc, want, "meta")) == 0 &&
           strcmp(link.name, pudn_json_str(doc, want, "name")) == 0 &&
           same_list(doc, want, "peers", link.peers[0], sizeof(link.peers[0]), link.peer_count) &&
           same_list(doc, want, "relays", link.relays[0], sizeof(link.relays[0]), link.relay_count) &&
           same_list(doc, want, "sources", link.sources[0], sizeof(link.sources[0]), link.source_count),
         "link", name);

  if (ok && pudn_json_bool(doc, n, "exact", 0)) {
    pudn_buf out = { NULL, 0u, 0u, 0 };

    expect(pudn_link_format(&link, &out) == PUDN_PLAYER_OK && strcmp(out.data, text) == 0, "link written back", name);
    pudn_buf_free(&out);
  }
}

static void check_bad_link(const pudn_json_doc *doc, const char *name, const pudn_json_node *n) {
  pudn_parsed_uri link;

  (void)doc;
  expect(pudn_uri_parse(n->text, &link) != PUDN_PLAYER_OK, "refused link", name);
}

static void check_descriptor(const pudn_json_doc *doc, const char *name, const pudn_json_node *n) {
  const char *text = pudn_json_str(doc, n, "text");
  const char *content = pudn_json_str(doc, n, "content");
  uint8_t bytes[512];
  char digest[65];
  pudn_descriptor *desc = NULL;
  size_t len = from_hex(content, bytes, sizeof(bytes));
  int ok = pudn_descriptor_parse(text, strlen(text), &desc) == PUDN_PLAYER_OK && desc->total_bytes == len;

  expect(ok, "descriptor", name);

  for (uint32_t i = 0u; ok && i < desc->block_count; ++i) {
    ok = pudn_secure_sha256_hex(bytes + desc->offsets[i], (size_t)(desc->offsets[i + 1u] - desc->offsets[i]), digest) == PUDN_PLAYER_OK &&
         strcmp(digest, desc->digests[i]) == 0;
  }

  expect(ok, "blocks", name);

  if (ok && desc->is_signed) {
    uint8_t seed[32];
    char want[129];

    (void)from_hex(pudn_json_str(doc, pudn_json_root(doc), "publisherSeed"), seed, sizeof(seed));
    snprintf(want, sizeof(want), "%s", desc->signature);
    expect(pudn_descriptor_sign(desc, seed) == PUDN_PLAYER_OK && strcmp(desc->signature, want) == 0, "signature", name);
  }

  pudn_descriptor_free(desc);
}

static void check_bad_descriptor(const pudn_json_doc *doc, const char *name, const pudn_json_node *n) {
  pudn_descriptor *desc = NULL;

  (void)doc;
  expect(pudn_descriptor_parse(n->text, n->len, &desc) != PUDN_PLAYER_OK, "refused descriptor", name);
  pudn_descriptor_free(desc);
}

static void each(const pudn_json_doc *doc, const char *member, void (*check)(const pudn_json_doc *doc, const char *name, const pudn_json_node *n)) {
  const pudn_json_node *group = pudn_json_get(doc, pudn_json_root(doc), member);
  uint32_t seen = 0u;

  for (const pudn_json_node *n = group != NULL ? pudn_json_first(doc, group) : NULL; n != NULL; n = pudn_json_next(doc, n)) {
    check(doc, n->key, n);
    ++seen;
  }

  expect(seen > 0u, member, "has vectors");
}

/* Frames are opened by a connection holding the vector's keys and counters */
static void check_frames(const pudn_json_doc *doc, const pudn_json_node *session, const char *member) {
  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, session, member)); n != NULL; n = pudn_json_next(doc, n)) {
    int pair[2];
    pudn_secure_conn conn;
    uint8_t wire[1024], body[1024], got[1024];
    uint8_t kind = 0u;
    uint64_t count = 0u, want_kind = 0u;
    size_t got_len = 0u;

    memset(&conn, 0, sizeof(conn));

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
      expect(0, member, "socket pair");

      return;
    }

    int client = strcmp(pudn_json_str(doc, n, "from"), "client") == 0;
    const char *key = pudn_json_str(doc, session, client ? "clientToServerKey" : "serverToClientKey");
    size_t wire_len = from_hex(pudn_json_str(doc, n, "frame"), wire, sizeof(wire));
    size_t body_len = from_hex(pudn_json_str(doc, n, "body"), body, sizeof(body));

    (void)pudn_json_u64(doc, n, "count", &count);
    (void)pudn_json_u64(doc, n, "kind", &want_kind);
    (void)from_hex(key, conn.rx_key, sizeof(conn.rx_key));
    (void)from_hex(key, conn.tx_key, sizeof(conn.tx_key));
    conn.fd = pair[0];
    conn.caps_mask = PUDN_CAP_AEAD | PUDN_CAP_LZ77;
    conn.rx_nonce = count;
    expect(write(pair[1], wire, wire_len) == (ssize_t)wire_len && pudn_secure_recv_frame(&conn, &kind, got, sizeof(got), &got_len) == PUDN_PLAYER_OK &&
             kind == want_kind && got_len == body_len && memcmp(got, body, body_len) == 0, member, "opened");

    if (strcmp(member, "frames") == 0) {
      conn.caps_mask = PUDN_CAP_AEAD;
      conn.tx_nonce = count;
      expect(pudn_secure_send_frame(&conn, kind, body, body_len) == PUDN_PLAYER_OK && read(pair[1], got, sizeof(got)) == (ssize_t)wire_len &&
               memcmp(got, wire, wire_len) == 0, member, "sealed the same");
    }

    wire[wire_len - 1u] ^= 1u;
    conn.rx_nonce = count;
    expect(write(pair[1], wire, wire_len) == (ssize_t)wire_len && pudn_secure_recv_frame(&conn, &kind, got, sizeof(got), &got_len) != PUDN_PLAYER_OK,
           member, "refused when changed");
    close(pair[0]);
    close(pair[1]);
  }
}

typedef struct {
  int fd;
  const char *root;
  int32_t rc;
} answerer;

static int32_t only_root(void *user, uint32_t index, char root_hex[65]) {
  memcpy(root_hex, ((const answerer *)user)->root, 65u);

  return index == 0u;
}

static void *answer_main(void *arg) {
  answerer *a = (answerer *)arg;
  pudn_secure_conn conn;

  a->rc = pudn_secure_handshake_server(a->fd, PUDN_CAP_AEAD, only_root, a, &conn);

  return NULL;
}

/* The engine makes its own keys, so it answers the vector's first message with one of its own */
static void check_hello(const pudn_json_doc *doc, const pudn_json_node *session) {
  int pair[2];
  uint8_t hello[72], reply[72], key[32], proof[32], message[120];
  pthread_t thread;
  char text[96], digest[65];

  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
    expect(0, "handshake", "socket pair");

    return;
  }

  answerer a = { pair[0], pudn_json_str(doc, session, "root"), PUDN_PLAYER_ERR_NET };

  (void)from_hex(pudn_json_str(doc, session, "clientHello"), hello, sizeof(hello));

  if (pthread_create(&thread, NULL, answer_main, &a) != 0) {
    return;
  }

  int ok = write(pair[1], hello, sizeof(hello)) == (ssize_t)sizeof(hello) && pudn_net_recv_all(pair[1], reply, sizeof(reply)) == PUDN_PLAYER_OK;

  pthread_join(thread, NULL);

  int len = snprintf(text, sizeof(text), "PUDN-LINK-V1|%s", a.root);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, digest);
  (void)from_hex(digest, key, sizeof(key));
  memcpy(message, "server..", 8u);
  memcpy(message + 8, hello, sizeof(hello));
  memcpy(message + 8 + sizeof(hello), reply, 40u);
  hmac(key, message, sizeof(message), proof);
  ok = ok && a.rc == PUDN_PLAYER_OK && memcmp(reply, "PSW2", 4u) == 0 && memcmp(proof, reply + 40, 32u) == 0;
  expect(ok, "handshake", "the vector's first message is answered with a proof");
  close(pair[0]);
  close(pair[1]);
}

static void check_meeting(const pudn_json_doc *doc) {
  const pudn_json_node *meeting = pudn_json_get(doc, pudn_json_root(doc), "meeting");
  const char *root = pudn_json_str(doc, meeting, "root");
  uint8_t want[32], got[32];

  (void)from_hex(pudn_json_str(doc, meeting, "meetingId"), want, sizeof(want));
  expect(sdk_relay_meeting_id(root, got) == PUDN_SDK_OK && memcmp(got, want, 32u) == 0, "meeting", "relay id");
  (void)from_hex(pudn_json_str(doc, pudn_json_get(doc, meeting, "directory"), "key"), want, sizeof(want));
  expect(sdk_relay_directory_key(root, got) == PUDN_SDK_OK && memcmp(got, want, 32u) == 0, "meeting", "directory key");
}

static void check_sending(const pudn_json_doc *doc) {
  const pudn_json_node *sending = pudn_json_get(doc, pudn_json_root(doc), "sending");

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, sending, "codes")); n != NULL; n = pudn_json_next(doc, n)) {
    sdk_invite invite;
    char root[65] = "";
    const char *name = pudn_json_str(doc, n, "name");
    int ok = sdk_invite_read(pudn_json_str(doc, n, "text"), &invite) == PUDN_SDK_OK && strcmp(invite.code, pudn_json_str(doc, n, "code")) == 0;

    expect(ok && strcmp(invite.hints.name, name != NULL ? name : "") == 0 && (pudn_json_get(doc, n, "relays") == NULL ? invite.hints.relay_count == 0u : same_list(doc, n, "relays", invite.hints.relays[0], sizeof(invite.hints.relays[0]), invite.hints.relay_count)) &&
           (pudn_json_get(doc, n, "peers") == NULL ? invite.hints.peer_count == 0u : same_list(doc, n, "peers", invite.hints.peers[0], sizeof(invite.hints.peers[0]), invite.hints.peer_count)) && invite.circle == (pudn_json_get(doc, n, "circle") != NULL), "code", invite.code);
    expect(ok && sdk_invite_root(invite.code, root) == PUDN_SDK_OK && strcmp(root, pudn_json_str(doc, n, "place")) == 0, "place of a code", invite.code);
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, sending, "badCodes")); n != NULL; n = pudn_json_next(doc, n)) {
    sdk_invite invite;

    expect(sdk_invite_read(n->text, &invite) != PUDN_SDK_OK, "refused code", n->text);
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, sending, "devices")); n != NULL; n = pudn_json_next(doc, n)) {
    char id[PUDN_SDK_ID_BYTES];

    circle_id(pudn_json_str(doc, n, "code"), id);
    expect(strcmp(id, pudn_json_str(doc, n, "id")) == 0, "id of a device", id);
  }
}

static size_t bytes_of(const char *hex, uint8_t out[NOTICE_MOST_BYTES + 1u]) { return from_hex(hex, out, NOTICE_MOST_BYTES + 1u); }

static int same_text(const pudn_json_doc *doc, const pudn_json_node *n, const char *member, const char *text) {
  const char *want = pudn_json_str(doc, n, member);

  return strcmp(want != NULL ? want : "", text) == 0;
}

static int same_number(const pudn_json_doc *doc, const pudn_json_node *n, const char *member, uint64_t value) {
  uint64_t want = 0u;

  return pudn_json_u64(doc, n, member, &want) == PUDN_PLAYER_OK && want == value;
}

static void check_notice(const pudn_json_doc *doc, const pudn_json_node *n) {
  static const char *const KINDS[] = { "", "current", "withdrawn", "ended" };
  const pudn_json_node *want = pudn_json_get(doc, n, "parsed");
  const char *kind = pudn_json_str(doc, want, "kind");
  uint8_t bytes[NOTICE_MOST_BYTES + 1u];
  uint8_t again[NOTICE_MOST_BYTES];
  uint8_t seed[32];
  notice got;
  size_t len = bytes_of(pudn_json_str(doc, n, "bytes"), bytes);
  int ok = notice_read(bytes, len, &got) && notice_is_signed(bytes, len);

  expect(ok && strcmp(KINDS[got.kind], kind) == 0 && same_text(doc, want, "key", got.key) && same_text(doc, want, "root", got.root) &&
         same_text(doc, want, "meta", got.meta) && same_text(doc, want, "title", got.name) && same_text(doc, want, "name", got.label) &&
         same_number(doc, want, "number", got.number) && same_number(doc, want, "issued", got.issued) && same_number(doc, want, "expires", got.expires) &&
         same_number(doc, want, "bytes", got.bytes) && same_number(doc, want, "files", got.files), "notice", kind);
  (void)from_hex(pudn_json_str(doc, pudn_json_root(doc), "publisherSeed"), seed, sizeof(seed));
  expect(ok && notice_sign(&got, seed, again) == len && memcmp(again, bytes, len) == 0, "notice signed again", kind);
}

static void check_channels(const pudn_json_doc *doc) {
  const pudn_json_node *group = pudn_json_get(doc, pudn_json_root(doc), "channels");
  uint8_t before[NOTICE_MOST_BYTES + 1u];
  uint8_t bytes[NOTICE_MOST_BYTES + 1u];
  size_t before_len = 0u;
  char root[65] = "";
  notice got;

  expect(notice_place(pudn_json_str(doc, group, "key"), root) && same_text(doc, group, "place", root), "channels", "place");

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, group, "notices")); n != NULL; n = pudn_json_next(doc, n)) {
    check_notice(doc, n);
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, group, "badNotices")); n != NULL; n = pudn_json_next(doc, n)) {
    size_t len = bytes_of(n->text, bytes);

    expect(!notice_read(bytes, len, &got) || !notice_is_signed(bytes, len), "refused notice", n->text);
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, group, "order")); n != NULL; n = pudn_json_next(doc, n)) {
    size_t len = bytes_of(n->text, bytes);

    expect(notice_is_signed(bytes, len) && !notice_beats(bytes, len, bytes, len), "order", "signed, and not above itself");
    expect(before_len == 0u || (notice_beats(bytes, len, before, before_len) && !notice_beats(before, before_len, bytes, len)), "order", "above the one before");
    memcpy(before, bytes, len);
    before_len = len;
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, group, "links")); n != NULL; n = pudn_json_next(doc, n)) {
    char key[65];
    sdk_invite link;
    const char *text = pudn_json_str(doc, n, "text");

    expect(sdk_channel_link_read(text, key, &link) == PUDN_SDK_OK && same_text(doc, n, "key", key) && same_number(doc, n, "at", link.at) &&
           same_text(doc, n, "name", link.hints.name) && same_list(doc, n, "relays", link.hints.relays[0], sizeof(link.hints.relays[0]), link.hints.relay_count) &&
           same_list(doc, n, "peers", link.hints.peers[0], sizeof(link.hints.peers[0]), link.hints.peer_count), "link of a channel", text);
  }

  for (const pudn_json_node *n = pudn_json_first(doc, pudn_json_get(doc, group, "badLinks")); n != NULL; n = pudn_json_next(doc, n)) {
    char key[65];
    sdk_invite link;

    expect(sdk_channel_link_read(n->text, key, &link) != PUDN_SDK_OK, "refused link of a channel", n->text);
  }
}

static char *read_file(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  char *text = (char *)malloc(1u << 20);

  *len = f != NULL && text != NULL ? fread(text, 1u, 1u << 20, f) : 0u;

  if (f != NULL) {
    fclose(f);
  }

  return text;
}

int main(int argc, char **argv) {
  size_t len = 0u;
  char *text = argc == 2 ? read_file(argv[1], &len) : NULL;
  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, len) : NULL;

  if (doc == NULL) {
    fprintf(stderr, "Usage: check_engine vectors.json\n");

    return 2;
  }

  each(doc, "links", check_link);
  each(doc, "badLinks", check_bad_link);
  each(doc, "descriptors", check_descriptor);
  each(doc, "badDescriptors", check_bad_descriptor);

  const pudn_json_node *session = pudn_json_get(doc, pudn_json_root(doc), "session");

  check_frames(doc, session, "frames");
  check_frames(doc, session, "compressedFrames");
  check_hello(doc, session);
  check_meeting(doc);
  check_sending(doc);
  check_channels(doc);
  printf("  [%s] the engine: %d checks, %d failed\n", g_failed == 0 ? "OK" : "FAILED", g_checked, g_failed);
  pudn_json_free(doc);
  free(text);

  return g_failed == 0 ? 0 : 1;
}
