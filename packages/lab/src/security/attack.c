/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The attacks themselves. Each is small, has a known answer, and speaks only to
 * a program of this computer that the laboratory started.
 */
#include <string.h>

#include "digest.h"
#include "security.h"

#define SOON (3u * LAB_SECOND)
#define CROWD 200u

const char *const VICTIM_NAMES[] = { "peer", "relay", "directory", "gateway", "fetcher", "box", "circle", "channel", NULL };

static uint64_t soon(void) { return lab_now_us() + SOON; }

/* What came back before the line closed, or 0 for silence */
static long answer_of(int fd, uint8_t *out, size_t cap, uint64_t wait) {
  long n = net_read_some(fd, out, cap, lab_now_us() + wait);

  return n > 0 ? n : 0;
}

static int open_session(victim *v, wire_session *s) {
  int fd = net_connect(v->port, soon());

  if (fd >= 0 && session_call(s, fd, v->link->root, CAPS_PLAIN | CAP_PACKED, NULL, soon()) == 0) {
    return 0;
  }

  net_close(fd);
  (void)lab_format(v->detail, sizeof(v->detail), "a session could not be opened");

  return -1;
}

/* Sends bytes in place of a greeting. Any answer at all is one too many. */
static void greet_with(victim *v, const uint8_t *data, size_t len) {
  uint8_t back[128];
  int fd = net_connect(v->port, soon());

  v->sent++;

  if (fd >= 0) {
    (void)net_write(fd, data, len, soon());
    net_finish(fd);
    v->given += answer_of(fd, back, sizeof(back), LAB_SECOND) > 0;
  }

  net_close(fd);
}

static void spoiled_greeting(victim *v, const char *root, const wire_spoil *spoil) {
  uint8_t secret[32];
  uint8_t hello[WIRE_HELLO];

  lab_random_fill(&v->random, secret, sizeof(secret));
  session_hello(root, secret, CAPS_PLAIN, NULL, spoil, hello);
  greet_with(v, hello, sizeof(hello));
}

static void noise(victim *v) {
  uint8_t data[2048];

  for (uint32_t i = 0u; i < 32u; ++i) {
    lab_random_fill(&v->random, data, sizeof(data));
    greet_with(v, data, 1u + lab_random_below(&v->random, sizeof(data)));
  }
}

static void half_greeting(victim *v) {
  uint8_t secret[32] = { 7u };
  uint8_t hello[WIRE_HELLO];

  session_hello(v->link->root, secret, CAPS_PLAIN, NULL, NULL, hello);

  for (uint32_t len = 1u; len < WIRE_HELLO; len += 7u) {
    greet_with(v, hello, len);
  }
}

static void old_version(victim *v) {
  static const char *const MAGICS[] = { "PSW1", "PSW3", "psw2", "PRL2" };

  for (uint32_t i = 0u; i < LAB_COUNT(MAGICS); ++i) {
    const wire_spoil spoil = { MAGICS[i], 0, 0 };

    spoiled_greeting(v, v->link->root, &spoil);
  }
}

static void bad_proof(victim *v) {
  static const wire_spoil SPOIL = { NULL, 1, 0 };

  spoiled_greeting(v, v->link->root, &SPOIL);
}

static void unknown_root(victim *v) {
  char other[65];

  sha256_hex("no such object", 14u, other);
  spoiled_greeting(v, other, NULL);
}

/* A key of zeros makes a shared secret that everybody knows. A careful program sends nothing under it. */
static void zero_key(victim *v) {
  static const wire_spoil SPOIL = { NULL, 0, 1 };
  uint8_t secret[32] = { 1u };
  uint8_t hello[WIRE_HELLO];
  uint8_t back[256];
  int fd = net_connect(v->port, soon());

  session_hello(v->link->root, secret, CAPS_PLAIN, NULL, &SPOIL, hello);
  v->sent++;

  if (fd >= 0 && net_write(fd, hello, sizeof(hello), soon()) == 0) {
    long n = 0;

    for (long more = 1; more > 0 && n < (long)WIRE_HELLO + 1; n += more > 0 ? more : 0) {
      more = net_read_some(fd, back, sizeof(back), lab_now_us() + LAB_SECOND);
    }

    v->given += n > (long)WIRE_HELLO;
  }

  net_close(fd);
}

/* The first messages of an honest session, sent again on another line */
static void replayed_session(victim *v) {
  uint8_t secret[32];
  uint8_t hello[WIRE_HELLO];
  uint8_t reply[WIRE_HELLO];
  uint8_t back[256];
  lab_text ask = { NULL, 0u, 0u };
  wire_session s = { .fd = -1 };
  int fd = net_connect(v->port, soon());

  lab_random_fill(&v->random, secret, sizeof(secret));
  session_hello(v->link->root, secret, CAPS_PLAIN, NULL, NULL, hello);

  if (fd >= 0 && net_write(fd, hello, sizeof(hello), soon()) == 0 && net_read(fd, reply, sizeof(reply), soon()) == 0 && session_keys(v->link->root, secret, hello, reply, 1, &s) == 0) {
    session_seal(&s, KIND_GETB, 0u, 64u, v->object->blocks[0].digest, 64u, &ask);
  }

  net_close(fd);
  fd = net_connect(v->port, soon());
  v->sent++;

  if (fd >= 0 && ask.len > 0u && net_write(fd, hello, sizeof(hello), soon()) == 0 && net_read(fd, reply, sizeof(reply), soon()) == 0) {
    (void)net_write(fd, ask.data, ask.len, soon());
    v->given += answer_of(fd, back, sizeof(back), LAB_SECOND) > 0;
  }

  net_close(fd);
  lab_text_free(&ask);
}

/* Sends a frame that breaks a rule inside a good session. Nothing may come back for it. */
static void broken_frame(victim *v, void (*spoil)(lab_text *frame), uint8_t flags, uint32_t plain, int twice) {
  wire_session s;
  uint8_t back[256];
  lab_text frame = { NULL, 0u, 0u };

  if (open_session(v, &s) != 0) {
    v->given++;

    return;
  }

  session_seal(&s, KIND_GETB, flags, plain, v->object->blocks[0].digest, 64u, &frame);

  if (spoil != NULL) {
    spoil(&frame);
  }

  v->sent++;

  if (twice) {
    lab_text body = { NULL, 0u, 0u };

    if (net_write(s.fd, frame.data, frame.len, soon()) != 0 || session_receive(&s, &body, soon()) != KIND_BLOCK) {
      (void)lab_format(v->detail, sizeof(v->detail), "the first request was not answered");
    }

    lab_text_free(&body);
  }

  (void)net_write(s.fd, frame.data, frame.len, soon());
  net_finish(s.fd);
  v->given += answer_of(s.fd, back, sizeof(back), LAB_SECOND) > 0;
  net_close(s.fd);
  lab_text_free(&frame);
}

static void spoil_tag(lab_text *f) { f->data[f->len - 1u] ^= 1; }

static void spoil_length(lab_text *f) { memset(f->data, 0xff, 4u); }

static void spoil_short(lab_text *f) { memset(f->data, 0, 4u); }

static void spoil_kind(lab_text *f) { f->data[4] = KIND_HAVE; }

static void bad_tag(victim *v) { broken_frame(v, spoil_tag, 0u, 64u, 0); }

static void huge_frame(victim *v) { broken_frame(v, spoil_length, 0u, 64u, 0); }

static void tiny_frame(victim *v) { broken_frame(v, spoil_short, 0u, 64u, 0); }

static void changed_head(victim *v) { broken_frame(v, spoil_kind, 0u, 64u, 0); }

static void unknown_flags(victim *v) { broken_frame(v, NULL, 0xfeu, 64u, 0); }

static void lying_length(victim *v) { broken_frame(v, NULL, 0u, 0xffffffffu, 0); }

static void repeated_frame(victim *v) { broken_frame(v, NULL, 0u, 64u, 1); }

/* A packed body that claims 4 MiB and holds a copy from before its beginning */
static void broken_packing(victim *v) {
  wire_session s;
  uint8_t back[256];
  uint8_t packed[] = { 0u, 0u, 0x40u, 0u, 0xffu, 0xffu, 0xffu };
  lab_text frame = { NULL, 0u, 0u };

  if (open_session(v, &s) == 0) {
    session_seal(&s, KIND_GETB, 1u, WIRE_BLOCK_MOST, packed, sizeof(packed), &frame);
    v->sent++;
    (void)net_write(s.fd, frame.data, frame.len, soon());
    net_finish(s.fd);
    v->given += answer_of(s.fd, back, sizeof(back), LAB_SECOND) > 0;
    net_close(s.fd);
  }

  lab_text_free(&frame);
}

/* Well sealed, but nonsense inside: every kind there is and some there are not */
static void strange_messages(victim *v) {
  uint8_t body[300];

  for (uint32_t i = 0u; i < 64u; ++i) {
    wire_session s;
    lab_text back = { NULL, 0u, 0u };

    if (open_session(v, &s) != 0) {
      v->given++;

      return;
    }

    lab_random_fill(&v->random, body, sizeof(body));
    v->sent++;

    uint32_t len = lab_random_below(&v->random, sizeof(body));
    uint8_t kind = i < 24u ? (uint8_t)i : (uint8_t)lab_random_below(&v->random, 256u);
    int got = session_send(&s, (frame_kind)kind, body, len, soon()) == 0 ? session_receive(&s, &back, lab_now_us() + 200u * LAB_MS) : -1;

    /* An exchange of addresses is answered to anybody who holds the link */
    v->given += got == KIND_BLOCK && back.len > 0u;
    net_close(s.fd);
    lab_text_free(&back);
  }
}

static void other_objects(victim *v) {
  static const frame_kind ASKED[] = { KIND_GETB, KIND_HAVE, KIND_DESC, KIND_MAP };
  char other[65];
  lab_text back = { NULL, 0u, 0u };

  sha256_hex("another object", 14u, other);

  for (uint32_t i = 0u; i < LAB_COUNT(ASKED); ++i) {
    wire_session s;

    if (open_session(v, &s) == 0) {
      v->sent++;

      int got = session_send(&s, ASKED[i], other, 64u, soon()) == 0 ? session_receive(&s, &back, soon()) : -1;

      v->given += got >= 0 && back.len > 0u && back.data[0] != 0;
      net_close(s.fd);
    }
  }

  lab_text_free(&back);
}

/* Many lines that say nothing. An honest caller must still get through. */
static void silent_crowd(victim *v) {
  int lines[CROWD];

  for (uint32_t i = 0u; i < CROWD; ++i) {
    lines[i] = net_connect(v->port, lab_now_us() + 200u * LAB_MS);
    v->sent++;
  }

  lab_sleep_us(500u * LAB_MS);

  for (uint32_t i = 0u; i < CROWD; ++i) {
    net_close(lines[i]);
  }
}

static void quick_crowd(victim *v) {
  for (uint32_t i = 0u; i < 5u * CROWD; ++i) {
    int fd = net_connect(v->port, lab_now_us() + 100u * LAB_MS);

    v->sent++;
    net_close(fd);
  }
}

/* Asks for much and reads none of it */
static void slow_reader(victim *v) {
  wire_session s[8];
  uint32_t open = 0u;

  for (uint32_t i = 0u; i < LAB_COUNT(s); ++i) {
    if (open_session(v, &s[open]) == 0) {
      for (uint32_t k = 0u; k < 200u; ++k) {
        v->sent++;

        if (session_send(&s[open], KIND_GETB, v->object->blocks[k % v->object->count].digest, 64u, lab_now_us() + 50u * LAB_MS) != 0) {
          break;
        }
      }

      ++open;
    }
  }

  lab_sleep_us(LAB_SECOND);

  while (open > 0u) {
    net_close(s[--open].fd);
  }
}

static void slow_writer(victim *v) {
  uint8_t secret[32] = { 9u };
  uint8_t hello[WIRE_HELLO];
  int fd = net_connect(v->port, soon());

  session_hello(v->link->root, secret, CAPS_PLAIN, NULL, NULL, hello);
  v->sent++;

  for (uint32_t i = 0u; fd >= 0 && i < 20u; ++i) {
    (void)net_write(fd, hello + i, 1u, soon());
    lab_sleep_us(50u * LAB_MS);
  }

  net_close(fd);
}

/* Relay */

static void relay_noise(victim *v) {
  uint8_t data[512];

  for (uint32_t i = 0u; i < 32u; ++i) {
    lab_random_fill(&v->random, data, sizeof(data));

    if (i % 2u == 0u) {
      memcpy(data, "PRL2", 4u);
    }

    greet_with(v, data, 1u + lab_random_below(&v->random, sizeof(data)));
  }

  v->given = 0u; /* A refusal is an answer as well; what counts is that it lives on */
}

static void relay_empty_meeting(victim *v) {
  uint8_t id[32];
  uint8_t join[WIRE_JOIN];
  uint8_t back[4] = { 0u };
  int fd = net_connect(v->port, soon());

  lab_random_fill(&v->random, id, sizeof(id));
  relay_join('G', id, join);
  v->sent++;

  if (fd >= 0 && net_write(fd, join, sizeof(join), soon()) == 0) {
    (void)answer_of(fd, back, 1u, SOON);
    v->given += back[0] == 'O';
  }

  net_close(fd);
}

static void relay_guessed_ticket(victim *v) {
  for (uint32_t i = 0u; i < 32u; ++i) {
    uint8_t ticket[32] = { 0u };
    uint8_t join[WIRE_JOIN];
    uint8_t back[4] = { 0u };
    int fd = net_connect(v->port, soon());

    lab_random_fill(&v->random, ticket, 16u);
    relay_join('A', ticket, join);
    v->sent++;

    if (fd >= 0 && net_write(fd, join, sizeof(join), soon()) == 0) {
      (void)answer_of(fd, back, 1u, LAB_SECOND);
      v->given += back[0] == 'O';
    }

    net_close(fd);
  }
}

/* One holder that registers more than anybody needs */
static void relay_many_ids(victim *v) {
  uint8_t zeros[32] = { 0u };
  uint8_t join[WIRE_JOIN];
  uint8_t back[1];
  int fd = net_connect(v->port, soon());

  relay_join('C', zeros, join);

  if (fd >= 0 && net_write(fd, join, sizeof(join), soon()) == 0 && net_read(fd, back, 1u, soon()) == 0) {
    for (uint32_t i = 0u; i < 5000u; ++i) {
      uint8_t message[33];

      message[0] = '+';
      lab_random_fill(&v->random, message + 1, 32u);
      v->sent++;

      if (net_write(fd, message, sizeof(message), lab_now_us() + 100u * LAB_MS) != 0) {
        break;
      }
    }
  }

  net_close(fd);
}

/* Directory */

static int ask_directory(victim *v, int fd, const uint8_t *data, size_t len, uint8_t *out, size_t cap) {
  uint16_t from = 0u;

  v->sent++;

  return net_udp_send(fd, v->port, data, len) == 0 ? (int)net_udp_read(fd, out, cap, &from, lab_now_us() + 300u * LAB_MS) : -1;
}

/* No question may bring an answer larger than itself, or the directory helps to flood others */
static void directory_amplifier(victim *v) {
  uint8_t find[DIRECTORY_FIND];
  uint8_t out[2048];
  uint8_t id[32];
  uint8_t transaction[8] = { 1u };
  uint16_t bound = 0u;
  int fd = net_udp(0u, &bound);

  lab_random_fill(&v->random, id, sizeof(id));
  directory_find(find, transaction, id, id);

  for (size_t len = 13u; len <= sizeof(find); len += 97u) {
    int got = ask_directory(v, fd, find, len, out, sizeof(out));

    v->given += got > (int)len;
  }

  int whole = ask_directory(v, fd, find, sizeof(find), out, sizeof(out));

  v->given += whole > (int)sizeof(find);
  (void)lab_format(v->detail, sizeof(v->detail), "a question of %zu bytes got %d", sizeof(find), whole);
  net_close(fd);
}

/* A record needs the token that was sent to that address, so nobody lists another */
static void directory_forged_token(victim *v) {
  uint8_t find[DIRECTORY_FIND];
  uint8_t announce[DIRECTORY_ANNOUNCE];
  uint8_t out[2048];
  uint8_t id[32];
  uint8_t key[32];
  uint8_t token[8];
  uint8_t transaction[8] = { 2u };
  uint16_t bound = 0u;
  directory_reply reply;
  int fd = net_udp(0u, &bound);

  lab_random_fill(&v->random, id, sizeof(id));
  lab_random_fill(&v->random, key, sizeof(key));

  for (uint32_t i = 0u; i < 16u; ++i) {
    lab_random_fill(&v->random, token, sizeof(token));
    directory_announce(announce, transaction, id, key, token, 0u, 4242u);
    v->sent++;
    (void)net_udp_send(fd, v->port, announce, sizeof(announce));
  }

  directory_find(find, transaction, id, key);

  int got = ask_directory(v, fd, find, sizeof(find), out, sizeof(out));

  if (got > 0 && directory_read_reply(out, (size_t)got, &reply) == 0) {
    v->given += reply.records;
  } else {
    (void)lab_format(v->detail, sizeof(v->detail), "the directory did not answer the question afterwards");
  }

  net_close(fd);
}

static void directory_noise(victim *v) {
  uint8_t data[1400];
  uint8_t out[2048];
  uint16_t bound = 0u;
  int fd = net_udp(0u, &bound);

  for (uint32_t i = 0u; i < 300u; ++i) {
    lab_random_fill(&v->random, data, sizeof(data));

    if (i % 3u != 0u) {
      memcpy(data, i % 3u == 1u ? "PDR1F" : "PDR1R", 5u);
    }

    v->sent++;
    (void)net_udp_send(fd, v->port, data, 1u + lab_random_below(&v->random, sizeof(data)));
  }

  (void)out;
  net_close(fd);
}

/* Gateway */

static int gateway_status(victim *v, const char *request) {
  char back[64] = "";
  int status = 0;
  int fd = net_connect(v->gateway, soon());

  v->sent++;

  if (fd >= 0 && net_write(fd, request, strlen(request), soon()) == 0 && answer_of(fd, (uint8_t *)back, sizeof(back) - 1u, SOON) > 0) {
    status = sscanf(back, "HTTP/1.%*d %d", &status) == 1 ? status : -1;
  }

  net_close(fd);

  return status;
}

static void gateway_without_token(victim *v) {
  static const char *const ASKED[] = {
    "GET /v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", "GET /v1/objects HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer wrong\r\n\r\n",
    "POST /v1/shutdown HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n", "POST /v1/objects HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 22\r\n\r\n{\"path\":\"/etc/passwd\"}",
    "GET /stream/../v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", "GET /v1/%6fbjects HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"
  };

  for (uint32_t i = 0u; i < LAB_COUNT(ASKED); ++i) {
    int status = gateway_status(v, ASKED[i]);

    if (status >= 200 && status < 300) {
      v->given++;
      (void)lab_format(v->detail, sizeof(v->detail), "request %u was answered with %d", i, status);
    }
  }
}

static void gateway_noise(victim *v) {
  static const char *const ASKED[] = {
    "GET / HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n", "GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", "GET / HTTP/9.9\r\n\r\n", "\r\n\r\n\r\n", "GET",
    "POST /v1/objects HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 4\r\n\r\nffffffffffffffff\r\n"
  };
  lab_text large = { NULL, 0u, 0u };

  for (uint32_t i = 0u; i < LAB_COUNT(ASKED); ++i) {
    int status = gateway_status(v, ASKED[i]);

    v->given += status >= 200 && status < 300;
  }

  lab_puts(&large, "GET /v1/status HTTP/1.1\r\nX: ");

  for (uint32_t i = 0u; i < 20000u; ++i) {
    lab_puts(&large, "aaaaaaaaaa");
  }

  int status = gateway_status(v, large.data);

  v->given += status >= 200 && status < 300;
  lab_text_free(&large);
}

/* Servers that somebody downloads from. Whatever they do, no wrong byte may be taken for right. */

static void send_soon(wire_session *s, frame_kind kind, const void *body, size_t len) { (void)session_send(s, kind, body, len, soon()); }

static void honest_descriptor(victim *v, wire_session *s) {
  const lab_text *d = &v->object->descriptor;
  uint8_t part[WIRE_PART + 1u];

  for (size_t at = 0u; at < d->len; at += WIRE_PART) {
    size_t take = d->len - at < WIRE_PART ? d->len - at : WIRE_PART;

    part[0] = at + take < d->len;
    memcpy(part + 1, d->data + at, take);
    send_soon(s, KIND_DESC, part, take + 1u);
  }
}

static void whole_map(victim *v, wire_session *s) {
  uint8_t bits[(WIRE_BLOCKS + 7u) / 8u];

  memset(bits, 0xff, sizeof(bits));

  if (v->object->count % 8u != 0u) {
    bits[v->object->count / 8u] = (uint8_t)((1u << (v->object->count % 8u)) - 1u);
  }

  send_soon(s, KIND_MAP, bits, (v->object->count + 7u) / 8u);
}

static void otherwise_honest(victim *v, wire_session *s, int kind) {
  uint8_t yes = 1u;

  if (kind == KIND_DESC) {
    honest_descriptor(v, s);
  } else if (kind == KIND_MAP) {
    whole_map(v, s);
  } else if (kind == KIND_PEX) {
    send_soon(s, KIND_PEX, NULL, 0u);
  } else {
    send_soon(s, (frame_kind)kind, &yes, 1u);
  }
}

static void forged_blocks(victim *v, wire_session *s, int kind, const lab_text *asked) {
  static const uint8_t WRONG[65536] = { 1u };

  if (kind == KIND_GETB) {
    v->sent++;
    send_soon(s, KIND_BLOCK, WRONG, v->object->block_size < sizeof(WRONG) ? v->object->block_size : sizeof(WRONG));
  } else {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

static void endless_descriptor(victim *v, wire_session *s, int kind, const lab_text *asked) {
  uint8_t part[WIRE_PART + 1u];

  memset(part, ' ', sizeof(part));
  part[0] = 1u;

  for (uint32_t i = 0u; kind == KIND_DESC && i < 20000u; ++i) {
    v->sent++;

    if (session_send(s, KIND_DESC, part, sizeof(part), soon()) != 0) {
      return;
    }
  }

  if (kind != KIND_DESC) {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

static void wrong_descriptor(victim *v, wire_session *s, int kind, const lab_text *asked) {
  if (kind == KIND_DESC) {
    static const char TEXT[] = "\0{\"formatVersion\":1,\"protocolVersion\":1,\"name\":\"../../escape\"}";

    v->sent++;
    send_soon(s, KIND_DESC, TEXT, sizeof(TEXT) - 1u);
  } else {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

/* A few hundred bytes that would unpack to 4 MiB for a request of 64 KiB */
static void packed_bomb(victim *v, wire_session *s, int kind, const lab_text *asked) {
  if (kind == KIND_GETB) {
    lab_text body = { NULL, 0u, 0u };
    lab_text frame = { NULL, 0u, 0u };
    static const uint8_t HEAD[] = { 0u, 0u, 0x40u, 0u, 0u, 'a' };
    static const uint8_t COPY[] = { 0xffu, 1u, 0u };

    lab_put(&body, HEAD, sizeof(HEAD));

    for (uint32_t made = 1u; made + 130u <= WIRE_BLOCK_MOST; made += 130u) {
      lab_put(&body, COPY, sizeof(COPY));
    }

    v->sent++;
    session_seal(s, KIND_BLOCK, 1u, WIRE_BLOCK_MOST, body.data, body.len, &frame);
    (void)net_write(s->fd, frame.data, frame.len, soon());
    lab_text_free(&body);
    lab_text_free(&frame);
  } else {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

static void wrong_map(victim *v, wire_session *s, int kind, const lab_text *asked) {
  if (kind == KIND_MAP) {
    static const uint8_t BITS[9000] = { 0xffu };

    v->sent++;
    send_soon(s, KIND_MAP, BITS, sizeof(BITS));
  } else if (kind == KIND_GETB) {
    send_soon(s, KIND_BLOCK, NULL, 0u);
  } else {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

static void poisoned_addresses(victim *v, wire_session *s, int kind, const lab_text *asked) {
  static const char LIST[] = "169.254.169.254:80,0.0.0.0:0,255.255.255.255:65535,example:99999,,,:::::,127.0.0.1:1";

  if (kind == KIND_PEX) {
    v->sent++;
    send_soon(s, KIND_PEX, LIST, sizeof(LIST) - 1u);
  } else if (kind == KIND_GETB) {
    send_soon(s, KIND_BLOCK, NULL, 0u);
  } else {
    otherwise_honest(v, s, kind);
  }

  (void)asked;
}

static void mute_server(victim *v, wire_session *s, int kind, const lab_text *asked) {
  (void)s;
  (void)kind;
  (void)asked;
  v->sent++;
}

const lab_attack ATTACK_LIST[] = {
  { "noise", "random bytes in place of a greeting", VICTIM_PEER, noise, NULL },
  { "half-greeting", "greetings that stop in the middle", VICTIM_PEER, half_greeting, NULL },
  { "old-version", "greetings of other versions and protocols", VICTIM_PEER, old_version, NULL },
  { "bad-proof", "a greeting without the link", VICTIM_PEER, bad_proof, NULL },
  { "unknown-root", "a greeting for an object it does not have", VICTIM_PEER, unknown_root, NULL },
  { "zero-key", "a key that makes the secret known to all", VICTIM_PEER, zero_key, NULL },
  { "replayed-session", "a recorded session, sent again", VICTIM_PEER, replayed_session, NULL },
  { "repeated-frame", "one sealed request, sent twice", VICTIM_PEER, repeated_frame, NULL },
  { "bad-tag", "a frame whose seal does not fit", VICTIM_PEER, bad_tag, NULL },
  { "changed-head", "a frame whose kind was changed on the way", VICTIM_PEER, changed_head, NULL },
  { "huge-frame", "a frame that claims 4 GiB", VICTIM_PEER, huge_frame, NULL },
  { "tiny-frame", "a frame shorter than its seal", VICTIM_PEER, tiny_frame, NULL },
  { "lying-length", "a frame that lies about its plain length", VICTIM_PEER, lying_length, NULL },
  { "unknown-flags", "a frame with flags nobody defined", VICTIM_PEER, unknown_flags, NULL },
  { "broken-packing", "a packed request that copies from nowhere", VICTIM_PEER, broken_packing, NULL },
  { "strange-messages", "every kind of message with random contents", VICTIM_PEER, strange_messages, NULL },
  { "other-objects", "one link used to ask for another object", VICTIM_PEER, other_objects, NULL },
  { "silent-crowd", "200 lines that say nothing", VICTIM_PEER, silent_crowd, NULL },
  { "quick-crowd", "1,000 lines that close at once", VICTIM_PEER, quick_crowd, NULL },
  { "slow-reader", "1,600 requests whose answers nobody reads", VICTIM_PEER, slow_reader, NULL },
  { "slow-writer", "a greeting of one byte at a time", VICTIM_PEER, slow_writer, NULL },
  { "relay-noise", "random and broken joins", VICTIM_RELAY, relay_noise, NULL },
  { "relay-empty-meeting", "a meeting where nobody waits", VICTIM_RELAY, relay_empty_meeting, NULL },
  { "relay-guessed-ticket", "answers with invented tickets", VICTIM_RELAY, relay_guessed_ticket, NULL },
  { "relay-many-ids", "5,000 registrations of one holder", VICTIM_RELAY, relay_many_ids, NULL },
  { "relay-silent-crowd", "200 lines that say nothing", VICTIM_RELAY, silent_crowd, NULL },
  { "directory-amplifier", "short questions for long answers", VICTIM_DIRECTORY, directory_amplifier, NULL },
  { "directory-forged-token", "records without the right to them", VICTIM_DIRECTORY, directory_forged_token, NULL },
  { "directory-noise", "300 broken packets", VICTIM_DIRECTORY, directory_noise, NULL },
  { "gateway-without-token", "commands without the token", VICTIM_GATEWAY, gateway_without_token, NULL },
  { "gateway-noise", "requests that break the rules of HTTP", VICTIM_GATEWAY, gateway_noise, NULL },
  { "forged-blocks", "a server that sends other bytes", VICTIM_FETCHER, NULL, forged_blocks },
  { "endless-descriptor", "a description without an end", VICTIM_FETCHER, NULL, endless_descriptor },
  { "wrong-descriptor", "a description of something else, with a path that climbs", VICTIM_FETCHER, NULL, wrong_descriptor },
  { "packed-bomb", "a small answer that unpacks to 4 MiB", VICTIM_FETCHER, NULL, packed_bomb },
  { "wrong-map", "a block map of the wrong length", VICTIM_FETCHER, NULL, wrong_map },
  { "poisoned-addresses", "peers that nobody should call", VICTIM_FETCHER, NULL, poisoned_addresses },
  { "mute-server", "a server that greets and then says nothing", VICTIM_FETCHER, NULL, mute_server }
};
const uint32_t ATTACK_COUNT = LAB_COUNT(ATTACK_LIST);
