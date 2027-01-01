/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Holds this implementation against the examples published with the
 * specification. Both the examples and this were written from the same text by
 * different means, so an agreement says something about the text as well.
 */
#include <string.h>

#include "digest.h"
#include "wire.h"

typedef struct {
  vector_finding tell;
  void *context;
} teller;

static void judge(const teller *t, const char *group, const char *name, int ok, const char *detail) {
  char whole[200];

  (void)lab_format(whole, sizeof(whole), "%s: %s", group, name);
  t->tell(t->context, whole, ok, detail);
}

static int is_hex(const json *object, const char *key, const uint8_t *data, size_t len) {
  const char *want = json_str(object, key, "");
  char *got = (char *)lab_alloc(2u * len + 1u, 1u);

  lab_hex(data, len, got);

  int same = strcmp(got, want) == 0;

  lab_free(got);

  return same;
}

static int list_is(const json *want, const char list[][WIRE_ENDPOINT], uint32_t count) {
  int same = (want != NULL ? want->count : 0u) == count;
  uint32_t i = 0u;

  for (const json *m = want != NULL ? want->first : NULL; same && m != NULL; m = m->next, ++i) {
    same = m->text != NULL && strcmp(m->text, list[i]) == 0;
  }

  return same;
}

static void links(const teller *t, const json *all) {
  const json *good = json_get(all, "links");
  const json *bad = json_get(all, "badLinks");

  for (const json *m = good != NULL ? good->first : NULL; m != NULL; m = m->next) {
    wire_link link;
    char why[160] = "";
    const char *text = json_str(m, "text", "");
    const json *want = json_get(m, "parsed");
    const json *exact = json_get(m, "exact");
    int ok = link_read(text, &link, why) == 0 && strcmp(link.root, json_str(want, "root", "")) == 0 && strcmp(link.meta, json_str(want, "meta", "")) == 0 &&
             strcmp(link.name, json_str(want, "name", "")) == 0 && list_is(json_get(want, "peers"), (const char(*)[WIRE_ENDPOINT])link.peers, link.peer_count) &&
             list_is(json_get(want, "relays"), (const char(*)[WIRE_ENDPOINT])link.relays, link.relay_count) &&
             list_is(json_get(want, "sources"), (const char(*)[WIRE_ENDPOINT])link.webs, link.web_count);

    if (ok && exact != NULL && exact->yes) {
      lab_text again = { NULL, 0u, 0u };

      link_write(&again, &link);
      ok = strcmp(again.data, text) == 0;
      lab_text_free(&again);
    }

    judge(t, "link", m->key, ok, ok ? "read as it should be" : why);
  }

  for (const json *m = bad != NULL ? bad->first : NULL; m != NULL; m = m->next) {
    wire_link link;
    char why[160] = "";

    int refused = m->text != NULL && link_read(m->text, &link, why) != 0;

    judge(t, "bad link", m->key, refused, refused ? why : "it was accepted");
  }
}

static void descriptors(const teller *t, const json *all) {
  const json *good = json_get(all, "descriptors");
  const json *bad = json_get(all, "badDescriptors");

  for (const json *m = good != NULL ? good->first : NULL; m != NULL; m = m->next) {
    wire_object o;
    char why[160] = "";
    const char *text = json_str(m, "text", "");
    const char *content = json_str(m, "content", "");
    size_t len = strlen(content) / 2u;
    uint8_t *data = (uint8_t *)lab_alloc(len + 1u, 1u);
    int ok = object_read(&o, text, strlen(text), why) == 0 && lab_unhex(content, len, data) == 0 && o.size == len;

    for (uint32_t i = 0u; ok && i < o.count; ++i) {
      char digest[65];

      sha256_hex(data + o.blocks[i].offset, o.blocks[i].length, digest);
      ok = strcmp(digest, o.blocks[i].digest) == 0;
    }

    object_free(&o);
    lab_free(data);
    judge(t, "descriptor", m->key, ok, ok ? "every block and the root agree" : why);
  }

  for (const json *m = bad != NULL ? bad->first : NULL; m != NULL; m = m->next) {
    wire_object o;
    char why[160] = "";

    memset(&o, 0, sizeof(o));

    int refused = m->text != NULL && object_read(&o, m->text, strlen(m->text), why) != 0;

    if (!refused) {
      object_free(&o);
    }

    judge(t, "bad descriptor", m->key, refused, refused ? why : "it was accepted");
  }
}

static int frame_fits(const char *root, const uint8_t secret[32], const uint8_t *client, const uint8_t *server, int from_client, const json *f) {
  wire_session s;
  const char *body_hex = json_str(f, "body", "");
  const char *frame_hex = json_str(f, "frame", "");
  size_t len = strlen(body_hex) / 2u;
  size_t frame_len = strlen(frame_hex) / 2u;
  uint8_t *body = (uint8_t *)lab_alloc(len + 1u, 1u);
  uint8_t *frame = (uint8_t *)lab_alloc(frame_len + 1u, 1u);
  uint8_t kind = (uint8_t)json_num(f, "kind", 0.0);
  int ok = session_keys(root, secret, client, server, from_client, &s) == 0 && lab_unhex(body_hex, len, body) == 0 && lab_unhex(frame_hex, frame_len, frame) == 0 &&
           frame_len >= WIRE_HEAD + WIRE_TAG;

  s.sent = (uint64_t)json_num(f, "count", 0.0);

  if (ok && frame[5] == 0u) {
    lab_text sealed = { NULL, 0u, 0u };

    session_seal(&s, kind, 0u, (uint32_t)len, body, len, &sealed);
    ok = sealed.len == frame_len && memcmp(sealed.data, frame, frame_len) == 0;
    lab_text_free(&sealed);
  } else if (ok) {
    /* Compression is compared by unpacking */
    lab_text plain = { NULL, 0u, 0u };
    uint8_t nonce[12] = { 0u };
    size_t inner = frame_len - WIRE_HEAD - WIRE_TAG;

    for (uint32_t i = 0u; i < 8u; ++i) {
      nonce[4u + i] = (uint8_t)(s.sent >> (8u * i));
    }

    uint32_t claimed = (uint32_t)frame[6] << 24 | (uint32_t)frame[7] << 16 | (uint32_t)frame[8] << 8 | frame[9];

    ok = aead_open(s.tx, nonce, frame + 4, 6u, frame + WIRE_HEAD, inner, frame + WIRE_HEAD + inner) == 0 && wire_unpack(frame + WIRE_HEAD, inner, claimed, &plain) == 0 &&
         plain.len == len && memcmp(plain.data, body, len) == 0;
    lab_text_free(&plain);
  }

  lab_free(body);
  lab_free(frame);

  return ok;
}

static void sessions(const teller *t, const json *all) {
  const json *v = json_get(all, "session");
  const char *root = json_str(v, "root", "");
  uint8_t secret[2][32];
  uint8_t client[WIRE_HELLO];
  uint8_t server[WIRE_HELLO];
  uint8_t shared[32];
  wire_session s;

  if (v == NULL || strlen(json_str(v, "clientSecret", "")) != 64u || strlen(json_str(v, "serverSecret", "")) != 64u ||
      lab_unhex(json_str(v, "clientSecret", ""), 32u, secret[0]) != 0 || lab_unhex(json_str(v, "serverSecret", ""), 32u, secret[1]) != 0) {
    judge(t, "session", "example", 0, "the examples hold no session");

    return;
  }

  session_hello(root, secret[0], CAPS_PLAIN, NULL, NULL, client);
  session_hello(root, secret[1], CAPS_PLAIN, client, NULL, server);
  judge(t, "session", "hello of the client", is_hex(v, "clientHello", client, sizeof(client)), "compared byte for byte");
  judge(t, "session", "hello of the server", is_hex(v, "serverHello", server, sizeof(server)), "compared byte for byte");
  x25519(shared, secret[0], server + 8);
  judge(t, "session", "shared secret", is_hex(v, "shared", shared, sizeof(shared)), "compared byte for byte");

  int ok = session_keys(root, secret[0], client, server, 1, &s) == 0;

  judge(t, "session", "key from client to server", ok && is_hex(v, "clientToServerKey", s.tx, 32u), "compared byte for byte");
  judge(t, "session", "key from server to client", ok && is_hex(v, "serverToClientKey", s.rx, 32u), "compared byte for byte");

  static const char *const LISTS[] = { "frames", "compressedFrames" };

  for (uint32_t i = 0u; i < 2u; ++i) {
    const json *list = json_get(v, LISTS[i]);
    uint32_t n = 0u;

    for (const json *f = list != NULL ? list->first : NULL; f != NULL; f = f->next) {
      int from_client = strcmp(json_str(f, "from", ""), "client") == 0;
      char name[64];

      (void)lab_format(name, sizeof(name), "%s frame %u", i == 0u ? "plain" : "compressed", ++n);
      judge(t, "session", name, frame_fits(root, secret[from_client ? 0 : 1], client, server, from_client, f), i == 0u ? "sealed to the same bytes" : "opened to the same bytes");
    }
  }
}

static void meetings(const teller *t, const json *all) {
  const json *v = json_get(all, "meeting");
  const json *relay = json_get(v, "relay");
  const json *directory = json_get(v, "directory");
  const char *root = json_str(v, "root", "");
  uint8_t id[32];
  uint8_t key[32];
  uint8_t join[WIRE_JOIN];
  uint8_t packet[DIRECTORY_FIND];
  uint8_t transaction[8];
  uint8_t ticket[32] = { 0u };
  uint8_t sender[32];
  uint8_t token[8];

  for (uint8_t i = 0u; i < 16u; ++i) {
    ticket[i] = i;
    transaction[i % 8u] = i % 8u;
  }

  memset(sender, 0x11, sizeof(sender));
  memset(token, 0x22, sizeof(token));

  if (v == NULL) {
    return;
  }

  relay_meeting(root, id);
  judge(t, "relay", "meeting id", is_hex(v, "meetingId", id, 32u), "compared byte for byte");

  static const struct { const char *name; char role; } JOINS[] = { { "offer", 'C' }, { "get", 'G' }, { "answer", 'A' } };

  for (uint32_t i = 0u; i < 3u; ++i) {
    relay_join(JOINS[i].role, i == 0u ? NULL : i == 1u ? id : ticket, join);
    judge(t, "relay", JOINS[i].name, is_hex(relay, JOINS[i].name, join, sizeof(join)), "compared byte for byte");
  }

  directory_key(id, key);
  judge(t, "directory", "key", is_hex(directory, "key", key, 32u), "compared byte for byte");
  directory_find(packet, transaction, sender, key);
  judge(t, "directory", "find", is_hex(directory, "find", packet, DIRECTORY_FIND), "compared byte for byte");
  directory_announce(packet, transaction, sender, key, token, 1u, 47790u);
  judge(t, "directory", "announce", is_hex(directory, "announce", packet, DIRECTORY_ANNOUNCE), "compared byte for byte");

  uint8_t reply[73];
  directory_reply read;
  int ok = lab_unhex(json_str(directory, "emptyReply", ""), strlen(json_str(directory, "emptyReply", "")) == 146u ? 73u : 0u, reply) == 0 &&
           directory_read_reply(reply, sizeof(reply), &read) == 0 && read.seen_port == 47700u && read.records == 0u && read.nodes == 0u && memcmp(read.token, token, 8u) == 0;

  judge(t, "directory", "empty reply", ok, "read as it should be");

  lab_text lan = { NULL, 0u, 0u };

  lan_announcement(root, 47700u, 47780u, &lan);
  judge(t, "local network", "announcement", strcmp(lan.data, json_str(v, "lan", "")) == 0, "compared byte for byte");
  lab_text_free(&lan);
}

static void sendings(const teller *t, const json *all) {
  const json *group = json_get(all, "sending");
  const json *codes = json_get(group, "codes");
  const json *bad = json_get(group, "badCodes");
  const json *devices = json_get(group, "devices");
  const json *talk = json_get(group, "talk");
  drop_invite invite;

  for (const json *c = codes != NULL ? codes->first : NULL; c != NULL; c = c->next) {
    char place[65] = "";
    const json *circle = json_get(c, "circle");
    int ok = drop_read(json_str(c, "text", ""), &invite) == 0 && strcmp(invite.code, json_str(c, "code", "")) == 0;

    if (ok) {
      drop_place(invite.code, place);
    }

    ok = ok && strcmp(place, json_str(c, "place", "")) == 0 && invite.circle == (circle != NULL && circle->yes) && strcmp(invite.name, json_str(c, "name", "")) == 0 &&
         list_is(json_get(c, "peers"), (const char(*)[WIRE_ENDPOINT])invite.peers, invite.peer_count) &&
         list_is(json_get(c, "relays"), (const char(*)[WIRE_ENDPOINT])invite.relays, invite.relay_count);
    judge(t, "code", c->key, ok, "read, and its place derived");
  }

  for (const json *c = bad != NULL ? bad->first : NULL; c != NULL; c = c->next) {
    judge(t, "refused code", c->key, drop_read(c->text, &invite) != 0, "must not be taken");
  }

  for (const json *d = devices != NULL ? devices->first : NULL; d != NULL; d = d->next) {
    char id[DROP_ID];

    drop_device(json_str(d, "code", ""), id);
    judge(t, "device", json_str(d, "id", ""), strcmp(id, json_str(d, "id", "")) == 0, "compared byte for byte");
  }

  if (talk != NULL) {
    uint8_t caller[32];
    uint8_t host[32];
    char commit[65];
    char seal[65];
    char check[7] = "";

    drop_commit(json_str(talk, "callerNumber", ""), commit);
    drop_seal(json_str(talk, "root", ""), json_str(talk, "meta", ""), seal);

    if (strlen(json_str(talk, "clientToServerKey", "")) == 64u && strlen(json_str(talk, "serverToClientKey", "")) == 64u &&
        lab_unhex(json_str(talk, "clientToServerKey", ""), 32u, caller) == 0 && lab_unhex(json_str(talk, "serverToClientKey", ""), 32u, host) == 0) {
      drop_check(caller, host, json_str(talk, "callerNumber", ""), json_str(talk, "hostNumber", ""), check);
    }

    judge(t, "conversation", "commitment", strcmp(commit, json_str(talk, "commit", "")) == 0, "compared byte for byte");
    judge(t, "conversation", "seal", strcmp(seal, json_str(talk, "seal", "")) == 0, "compared byte for byte");
    judge(t, "conversation", "check digits", strcmp(check, json_str(talk, "check", "")) == 0, "compared byte for byte");
  }
}

/* A notice is taken only when its layout, its rules, and its signature fit */
static void channels(const teller *t, const json *all) {
  const json *group = json_get(all, "channels");
  const json *notices = json_get(group, "notices");
  const json *bad_notices = json_get(group, "badNotices");
  const json *links = json_get(group, "links");
  const json *bad = json_get(group, "badLinks");
  char place[65];

  for (const json *n = notices != NULL ? notices->first : NULL; n != NULL; n = n->next) {
    static const char *const KINDS[] = { "", "current", "withdrawn", "ended" };
    const char *text = json_str(n, "bytes", "");
    const json *want = json_get(n, "parsed");
    size_t len = strlen(text) / 2u;
    uint8_t bytes[NOTICE_MOST];
    wire_notice read;
    int ok = len <= sizeof(bytes) && lab_unhex(text, len, bytes) == 0 && notice_look(bytes, len, &read) == 0 && read.kind < LAB_COUNT(KINDS);
    const char *root = json_str(want, "root", "");

    ok = ok && strcmp(KINDS[read.kind], json_str(want, "kind", "")) == 0 && (uint64_t)json_num(want, "number", 0.0) == read.number &&
         (root[0] == '\0' ? strspn(read.root, "0") == 64u : strcmp(read.root, root) == 0);
    judge(t, "notice", n->key, ok, "read as it should be");
  }

  for (const json *n = bad_notices != NULL ? bad_notices->first : NULL; n != NULL; n = n->next) {
    const char *text = n->text != NULL ? n->text : "";
    size_t len = strlen(text) / 2u;
    uint8_t bytes[NOTICE_MOST + 1u];
    wire_notice read;
    int refused = len > sizeof(bytes) || lab_unhex(text, len, bytes) != 0 || notice_look(bytes, len, &read) != 0;

    judge(t, "bad notice", n->key, refused, refused ? "must not be taken" : "it was accepted");
  }

  for (const json *l = links != NULL ? links->first : NULL; l != NULL; l = l->next) {
    judge(t, "link of a channel", l->key, channel_place(json_str(l, "text", ""), place) == 0 && strcmp(place, json_str(group, "place", "")) == 0, "read, and its place derived");
  }

  for (const json *l = bad != NULL ? bad->first : NULL; l != NULL; l = l->next) {
    judge(t, "refused link of a channel", l->key, channel_place(l->text, place) != 0, "must not be taken");
  }
}

int vectors_check(const char *path, vector_finding tell, void *context, char why[160]) {
  teller t = { tell, context };
  json *all = json_load(path, why);

  if (all == NULL) {
    return -1;
  }

  links(&t, all);
  descriptors(&t, all);
  sessions(&t, all);
  meetings(&t, all);
  sendings(&t, all);
  channels(&t, all);
  json_free(all);

  return 0;
}
