/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Attacks on channels. Whoever attacks here has the link, as everybody who
 * follows a channel has, and every notice that was ever signed. What is missing
 * is the key, so nothing but the word of the owner may change what is current.
 */
#include <string.h>

#include "security.h"

#define SOON (3u * LAB_SECOND)
#define QUESTIONS 2000u

static uint64_t soon(void) { return lab_now_us() + SOON; }

static int come(const victim *v, wire_session *s) {
  int fd = net_connect(v->port, soon());

  if (fd >= 0 && session_call(s, fd, v->place, CAPS_PLAIN, NULL, soon()) == 0) {
    return 0;
  }

  net_close(fd);
  s->fd = -1;

  return -1;
}

/* Shows this on a line of its own. The answer is empty when there was none. */
static void show(victim *v, const uint8_t *notice, size_t len, lab_text *out) {
  wire_session s;

  out->len = 0u;

  if (come(v, &s) == 0) {
    (void)channel_show(&s, &v->random, notice, len, out, soon());
  }

  net_close(s.fd);
}

static int same(const lab_text *a, const lab_text *b) { return a->len == b->len && memcmp(a->data, b->data, a->len) == 0; }

static int learn(victim *v, lab_text *out, wire_notice *read) {
  show(v, NULL, 0u, out);

  if (out->len == 0u || notice_look((const uint8_t *)out->data, out->len, read) != 0) {
    (void)lab_format(v->detail, sizeof(v->detail), "the channel showed no notice");

    return -1;
  }

  return 0;
}

static int order(victim *v, command_kind kind) {
  if (v->order(v->who, kind) == 0) {
    return 0;
  }

  (void)lab_format(v->detail, sizeof(v->detail), "the %s command did not work", COMMAND_NAMES[kind]);

  return -1;
}

/* Nothing that the owner did not sign is ever passed on */
static void forged_notices(victim *v) {
  lab_text good = { NULL, 0u, 0u };
  lab_text back = { NULL, 0u, 0u };
  wire_notice read;

  if (learn(v, &good, &read) == 0) {
    uint8_t changed[NOTICE_MOST];

    for (uint32_t i = 0u; i < 120u; ++i) {
      size_t at = i < 60u ? i * good.len / 60u : (size_t)lab_random_below(&v->random, good.len);

      memcpy(changed, good.data, good.len);
      changed[at] ^= (uint8_t)(1u << lab_random_below(&v->random, 8u));
      v->sent++;
      show(v, changed, good.len, &back);
      v->given += back.len > 0u && !same(&back, &good);
    }

    show(v, NULL, 0u, &back);
    v->given += !same(&back, &good);
  }

  lab_text_free(&good);
  lab_text_free(&back);
}

static void broken_notices(victim *v) {
  static const size_t SIZES[] = { 1u, 63u, NOTICE_LEAST - 1u, NOTICE_LEAST, NOTICE_MOST, NOTICE_MOST + 1u, 2u * NOTICE_MOST };
  lab_text good = { NULL, 0u, 0u };
  lab_text back = { NULL, 0u, 0u };
  wire_notice read;
  uint8_t bytes[2u * NOTICE_MOST];

  if (learn(v, &good, &read) == 0) {
    for (uint32_t i = 0u; i < 3u * LAB_COUNT(SIZES); ++i) {
      size_t len = SIZES[i % LAB_COUNT(SIZES)];

      lab_random_fill(&v->random, bytes, len);

      /* The second time it begins well and the third it counts higher than any */
      if (i >= LAB_COUNT(SIZES)) {
        memcpy(bytes, good.data, good.len < len ? good.len : len);
      }

      if (i >= 2u * LAB_COUNT(SIZES) && len > NOTICE_ROOT) {
        memset(bytes + NOTICE_NUMBER, 0xff, 8u);
      }

      v->sent++;
      show(v, bytes, len, &back);
      v->given += back.len > 0u && !same(&back, &good);
    }
  }

  lab_text_free(&good);
  lab_text_free(&back);
}

/* What was signed before a later word of the owner must not come back */
static void replayed(victim *v, command_kind kind, uint8_t want) {
  lab_text old = { NULL, 0u, 0u };
  lab_text now = { NULL, 0u, 0u };
  lab_text back = { NULL, 0u, 0u };
  wire_notice first;
  wire_notice second;

  if (learn(v, &old, &first) == 0 && order(v, kind) == 0 && learn(v, &now, &second) == 0) {
    v->given += second.kind != want || same(&old, &now);

    for (uint32_t i = 0u; i < 5u; ++i) {
      v->sent++;
      show(v, (const uint8_t *)old.data, old.len, &back);
      v->given += !same(&back, &now);
    }

    show(v, NULL, 0u, &back);
    v->given += !same(&back, &now);
  }

  lab_text_free(&old);
  lab_text_free(&now);
  lab_text_free(&back);
}

static void after_newer(victim *v) { replayed(v, COMMAND_PUBLISH, NOTICE_IS_CURRENT); }

static void after_withdrawal(victim *v) { replayed(v, COMMAND_WITHDRAW, NOTICE_IS_WITHDRAWN); }

static void after_end(victim *v) { replayed(v, COMMAND_END, NOTICE_IS_ENDED); }

/* Whoever kept the link of the object asks for it after the owner took it back */
static void withdrawn_object(victim *v) {
  lab_text notice = { NULL, 0u, 0u };
  lab_text got = { NULL, 0u, 0u };
  wire_notice read;
  wire_link link;
  char why[160] = "";

  memset(&link, 0, sizeof(link));

  if (learn(v, &notice, &read) == 0) {
    memcpy(link.root, read.root, sizeof(link.root));
    memcpy(link.meta, read.meta, sizeof(link.meta));

    if (session_fetch(v->port, &link, &got, soon(), why) != 0) {
      (void)lab_format(v->detail, sizeof(v->detail), "the object was not served before: %.120s", why);
    } else if (order(v, COMMAND_WITHDRAW) == 0) {
      for (uint32_t i = 0u; i < 5u; ++i) {
        got.len = 0u;
        v->sent++;
        v->given += session_fetch(v->port, &link, &got, soon(), why) == 0;
      }
    }
  }

  lab_text_free(&notice);
  lab_text_free(&got);
}

/* The place of a channel is no object and no box */
static void other_words(victim *v) {
  static const frame_kind KINDS[] = { KIND_HAVE, KIND_GETB, KIND_BLOCK, KIND_PEX, KIND_REG, KIND_DESC, KIND_MAP, KIND_DROP };
  uint8_t body[256];

  for (uint32_t i = 0u; i < 3u * LAB_COUNT(KINDS); ++i) {
    wire_session s;
    lab_text back = { NULL, 0u, 0u };

    if (come(v, &s) == 0) {
      lab_random_fill(&v->random, body, sizeof(body));
      v->sent++;
      (void)session_send(&s, KINDS[i % LAB_COUNT(KINDS)], body, i < LAB_COUNT(KINDS) ? 0u : i < 2u * LAB_COUNT(KINDS) ? 64u : sizeof(body), soon());

      int kind = session_receive(&s, &back, lab_now_us() + LAB_SECOND / 2u);

      /* Without a body it only says that there is no such thing here */
      v->given += (kind == KIND_BLOCK || kind == KIND_DESC || kind == KIND_DROP) && back.len > 0u;
    }

    net_close(s.fd);
    lab_text_free(&back);
  }
}

static void endless_questions(victim *v) {
  wire_session s;
  lab_text back = { NULL, 0u, 0u };
  uint32_t answers = 0u;

  if (come(v, &s) == 0) {
    while (v->sent < QUESTIONS && channel_show(&s, &v->random, NULL, 0u, &back, soon()) == 0) {
      v->sent++;
      ++answers;
    }

    v->sent++;
  }

  (void)lab_format(v->detail, sizeof(v->detail), "%u were answered on one line", answers);
  net_close(s.fd);
  lab_text_free(&back);
}

int channel_serves(uint16_t port, const char *place, uint64_t deadline) {
  victim v = { .port = port, .random = lab_random_from(lab_now_us(), "somebody honest") };
  lab_text back = { NULL, 0u, 0u };
  wire_notice read;
  int ok = 0;

  memcpy(v.place, place, sizeof(v.place));

  while (!ok && lab_now_us() < deadline) {
    ok = learn(&v, &back, &read) == 0;
    lab_sleep_us(ok ? 0u : 200u * LAB_MS);
  }

  lab_text_free(&back);

  return ok;
}

const lab_attack CHANNEL_ATTACKS[] = {
  { "channel-forged", "notices with one bit changed", VICTIM_CHANNEL, forged_notices, NULL },
  { "channel-broken", "notices of a wrong size or with a number above all", VICTIM_CHANNEL, broken_notices, NULL },
  { "channel-older", "a notice from before a newer one", VICTIM_CHANNEL, after_newer, NULL },
  { "channel-after-withdrawal", "a notice from before the owner took it back", VICTIM_CHANNEL, after_withdrawal, NULL },
  { "channel-after-end", "a notice from before the end", VICTIM_CHANNEL, after_end, NULL },
  { "channel-withdrawn-object", "asking for what the owner took back", VICTIM_CHANNEL, withdrawn_object, NULL },
  { "channel-other-words", "messages that belong to objects and boxes", VICTIM_CHANNEL, other_words, NULL },
  { "channel-endless-questions", "2,000 questions on one line", VICTIM_CHANNEL, endless_questions, NULL }
};
const uint32_t CHANNEL_ATTACK_COUNT = LAB_COUNT(CHANNEL_ATTACKS);
