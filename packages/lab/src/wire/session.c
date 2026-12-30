/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The handshake, sealed frames, and a careful download over them.
 */
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "digest.h"
#include "platform.h"
#include "wire.h"

static void number_out(uint8_t *out, uint32_t v) {
  for (uint32_t i = 0u; i < 4u; ++i) {
    out[i] = (uint8_t)(v >> (24u - 8u * i));
  }
}

static uint32_t number_in(const uint8_t *in) { return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3]; }

/* A secret of a session is drawn from the system, never from the seed of an experiment */
static void draw_secret(uint8_t out[32]) {
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);

  if (fd < 0 || read(fd, out, 32u) != 32) {
    lab_die("the system gives no random numbers");
  }

  close(fd);
}

void session_link_key(const char *root, uint8_t out[32]) {
  char text[96];

  (void)lab_format(text, sizeof(text), "PUDN-LINK-V1|%s", root);
  sha256_of(text, strlen(text), out);
}

void session_hello(const char *root, const uint8_t secret[32], uint32_t caps, const uint8_t *client, const wire_spoil *spoil, uint8_t out[WIRE_HELLO]) {
  uint8_t key[32];

  session_link_key(root, key);
  memcpy(out, spoil != NULL && spoil->magic != NULL ? spoil->magic : "PSW2", 4u);
  number_out(out + 4, caps);

  if (spoil != NULL && spoil->zero_key) {
    memset(out + 8, 0, 32u);
  } else {
    x25519_public(out + 8, secret);
  }

  digest_part parts[] = { { client != NULL ? "server.." : "client..", 8u }, { client != NULL ? client : out, client != NULL ? WIRE_HELLO : 40u }, { out, 40u } };

  hmac_sha256(key, parts, client != NULL ? 3u : 2u, out + 40);

  if (spoil != NULL && spoil->bad_proof) {
    out[40] ^= 1u;
  }
}

static int proof_fits(const char *root, const uint8_t *client, const uint8_t *server) {
  uint8_t key[32];
  uint8_t right[32];

  session_link_key(root, key);

  const uint8_t *who = server != NULL ? server : client;
  digest_part parts[] = { { server != NULL ? "server.." : "client..", 8u }, { client, server != NULL ? WIRE_HELLO : 40u }, { who, 40u } };

  hmac_sha256(key, parts, server != NULL ? 3u : 2u, right);

  return memcmp(who, "PSW2", 4u) == 0 && memcmp(right, who + 40, 32u) == 0;
}

int session_keys(const char *root, const uint8_t secret[32], const uint8_t client[WIRE_HELLO], const uint8_t server[WIRE_HELLO], int is_client, wire_session *out) {
  static const uint8_t ZERO[32];
  uint8_t link[32];
  uint8_t shared[32];
  uint8_t salt[32];
  uint8_t start[32];

  session_link_key(root, link);
  x25519(shared, secret, (is_client ? server : client) + 8);

  if (memcmp(shared, ZERO, 32u) == 0) {
    return -1;
  }

  digest_part hellos[] = { { "session.", 8u }, { client, WIRE_HELLO }, { server, WIRE_HELLO } };

  hmac_sha256(link, hellos, 3u, salt);

  digest_part one[] = { { shared, 32u } };

  hmac_sha256(salt, one, 1u, start);

  digest_part up[] = { { "pudn-c2s-key\1", 13u } };
  digest_part down[] = { { "pudn-s2c-key\1", 13u } };

  hmac_sha256(start, up, 1u, is_client ? out->tx : out->rx);
  hmac_sha256(start, down, 1u, is_client ? out->rx : out->tx);
  out->sent = 0u;
  out->got = 0u;
  out->caps = number_in(client + 4) & number_in(server + 4);

  return 0;
}

int session_call(wire_session *out, int fd, const char *root, uint32_t caps, const wire_spoil *spoil, uint64_t deadline) {
  uint8_t secret[32];
  uint8_t mine[WIRE_HELLO];

  memset(out, 0, sizeof(*out));
  out->fd = fd;
  draw_secret(secret);
  session_hello(root, secret, caps, NULL, spoil, mine);

  if (net_write(fd, mine, sizeof(mine), deadline) != 0 || net_read(fd, out->hello, sizeof(out->hello), deadline) != 0 || !proof_fits(root, mine, out->hello)) {
    return -1;
  }

  return session_keys(root, secret, mine, out->hello, 1, out);
}

int session_answer(wire_session *out, int fd, const char *root, uint32_t caps, uint64_t deadline) {
  uint8_t secret[32];
  uint8_t mine[WIRE_HELLO];

  memset(out, 0, sizeof(*out));
  out->fd = fd;

  if (net_read(fd, out->hello, sizeof(out->hello), deadline) != 0 || !proof_fits(root, out->hello, NULL)) {
    return -1;
  }

  draw_secret(secret);
  session_hello(root, secret, caps, out->hello, NULL, mine);

  if (net_write(fd, mine, sizeof(mine), deadline) != 0) {
    return -1;
  }

  return session_keys(root, secret, out->hello, mine, 0, out);
}

static void nonce_of(uint64_t count, uint8_t out[12]) {
  memset(out, 0, 4u);

  for (uint32_t i = 0u; i < 8u; ++i) {
    out[4u + i] = (uint8_t)(count >> (8u * i));
  }
}

void session_seal(wire_session *s, uint8_t kind, uint8_t flags, uint32_t plain, const void *body, size_t len, lab_text *out) {
  uint8_t head[WIRE_HEAD];
  uint8_t nonce[12];
  uint8_t tag[WIRE_TAG];
  size_t at = out->len + WIRE_HEAD;

  number_out(head, (uint32_t)len + WIRE_TAG);
  head[4] = kind;
  head[5] = flags;
  number_out(head + 6, plain);
  nonce_of(s->sent++, nonce);
  lab_put(out, head, sizeof(head));
  lab_put(out, body, len);
  aead_seal(s->tx, nonce, head + 4, 6u, (uint8_t *)out->data + at, len, tag);
  lab_put(out, tag, sizeof(tag));
}

int session_send(wire_session *s, frame_kind kind, const void *body, size_t len, uint64_t deadline) {
  lab_text frame = { NULL, 0u, 0u };

  session_seal(s, (uint8_t)kind, 0u, (uint32_t)len, body, len, &frame);

  int rc = net_write(s->fd, frame.data, frame.len, deadline);

  lab_text_free(&frame);

  return rc;
}

int wire_unpack(const uint8_t *data, size_t len, uint32_t plain, lab_text *out) {
  size_t at = 4u;
  size_t from = out->len;

  if (len < 4u || plain > WIRE_BLOCK_MOST + 64u || ((uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24) != plain) {
    return -1;
  }

  while (at < len) {
    uint32_t mark = data[at++];
    uint32_t count = mark < 128u ? mark + 1u : mark - 125u;

    if (out->len - from + count > plain) {
      return -1;
    }

    if (mark < 128u) {
      if (len - at < count) {
        return -1;
      }

      lab_put(out, data + at, count);
      at += count;
    } else {
      size_t back = len - at >= 2u ? (size_t)data[at] | (size_t)data[at + 1u] << 8 : 0u;

      at += 2u;

      if (back == 0u || back > out->len - from) {
        return -1;
      }

      for (uint32_t i = 0u; i < count; ++i) {
        char c = out->data[out->len - back];

        lab_put(out, &c, 1u);
      }
    }
  }

  return out->len - from == plain ? 0 : -1;
}

int session_receive(wire_session *s, lab_text *body, uint64_t deadline) {
  uint8_t head[WIRE_HEAD];
  uint8_t nonce[12];

  if (net_read(s->fd, head, sizeof(head), deadline) != 0) {
    return -1;
  }

  uint32_t len = number_in(head);
  uint32_t plain = number_in(head + 6);

  if (len < WIRE_TAG || len > WIRE_BLOCK_MOST + 64u || (head[5] & ~1u) != 0u || (head[5] == 0u && plain != len - WIRE_TAG) || (head[5] == 1u && (s->caps & CAP_PACKED) == 0u)) {
    return -1;
  }

  uint8_t *sealed = (uint8_t *)lab_alloc(len, 1u);

  nonce_of(s->got++, nonce);

  int rc = net_read(s->fd, sealed, len, deadline) == 0 && aead_open(s->rx, nonce, head + 4, 6u, sealed, len - WIRE_TAG, sealed + len - WIRE_TAG) == 0 ? 0 : -1;

  body->len = 0u;

  if (rc == 0 && head[5] == 1u) {
    rc = wire_unpack(sealed, len - WIRE_TAG, plain, body);
  } else if (rc == 0) {
    lab_put(body, sealed, len - WIRE_TAG);
  }

  lab_free(sealed);

  return rc == 0 ? head[4] : -1;
}

int session_descriptor(wire_session *s, const wire_link *link, wire_object *out, uint64_t deadline, char why[160]) {
  lab_text raw = { NULL, 0u, 0u };
  lab_text part = { NULL, 0u, 0u };
  char key[129];
  char digest[65];
  int more = 1;
  int rc = -1;

  /* The longer key is only for a peer that offers block maps as well */
  (void)lab_format(key, sizeof(key), "%s%s", link->root, (s->caps & CAP_MAP) != 0u ? link->meta : "");
  (void)lab_format(why, 160u, "the descriptor did not come");

  if (session_send(s, KIND_DESC, key, strlen(key), deadline) == 0) {
    while (more && session_receive(s, &part, deadline) == KIND_DESC && part.len > 0u && raw.len < (16u << 20)) {
      more = part.data[0];
      lab_put(&raw, part.data + 1, part.len - 1u);
    }

    if (!more) {
      sha256_hex(raw.data, raw.len, digest);
      rc = link->meta[0] != '\0' && strcmp(digest, link->meta) != 0 ? -1 : object_read(out, raw.data, raw.len, why);

      if (rc == 0 && strcmp(out->root, link->root) != 0) {
        object_free(out);
        rc = -1;
      }

      if (rc != 0) {
        (void)lab_format(why, 160u, "the descriptor does not belong to the link");
      }
    }
  }

  lab_text_free(&raw);
  lab_text_free(&part);

  return rc;
}

int session_block(wire_session *s, const char *digest, lab_text *out, uint64_t deadline) {
  char got[65];

  if (session_send(s, KIND_GETB, digest, 64u, deadline) != 0 || session_receive(s, out, deadline) != KIND_BLOCK) {
    return -1;
  }

  sha256_hex(out->data, out->len, got);

  return memcmp(got, digest, 64u) == 0 ? 0 : -1;
}

int session_fetch(uint16_t port, const wire_link *link, lab_text *out, uint64_t deadline, char why[160]) {
  int fd = net_connect(port, deadline);
  wire_session s;
  wire_object o;
  lab_text block = { NULL, 0u, 0u };
  int rc = -1;

  if (fd < 0 || session_call(&s, fd, link->root, CAPS_PLAIN | CAP_PACKED, NULL, deadline) != 0) {
    (void)lab_format(why, 160u, fd < 0 ? "nobody listens there" : "the handshake was refused");
  } else if (session_descriptor(&s, link, &o, deadline, why) == 0) {
    rc = 0;

    for (uint32_t i = 0u; rc == 0 && i < o.count; ++i) {
      rc = session_block(&s, o.blocks[i].digest, &block, deadline);

      if (rc == 0) {
        lab_put(out, block.data, block.len);
      } else {
        (void)lab_format(why, 160u, "block %u did not come or was wrong", i);
      }
    }

    (void)session_send(&s, KIND_BYE, NULL, 0u, deadline);
    object_free(&o);
  }

  lab_text_free(&block);
  net_close(fd);

  return rc;
}
