/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Attacks on those who wait for what others send, and on circles of devices.
 * Whoever attacks here knows the code: that is the one thing a box and a circle
 * give to strangers, so everything after it has to hold on its own.
 */
#include <string.h>

#include "digest.h"
#include "security.h"

#define SOON (3u * LAB_SECOND)
#define GUESTS 60u
#define CROWD 40u
#define CIRCLE_MOST 31u              /* Besides the one that keeps it */
#define ROSTER_GAP (250u * LAB_MS)   /* Half of what the keeper promises between two lists */

static uint64_t soon(void) { return lab_now_us() + SOON; }

/* The first words. -1 when there is no line or no welcome. */
static int come(uint16_t port, const char *place, const char *way, int false_number, wire_session *s) {
  char check[7];
  int fd = net_connect(port, soon());

  if (fd >= 0 && session_call(s, fd, place, CAPS_PLAIN, NULL, soon()) == 0 && drop_greet(s, way, "Mallory", false_number, check, soon()) == 0) {
    return 0;
  }

  net_close(fd);
  s->fd = -1;

  return -1;
}

static int say(wire_session *s, const char *text) { return drop_say(s, text, strlen(text), soon()); }

/* Whether the next word is this one; waiting is passed over */
static int hears(wire_session *s, const char *word, uint64_t wait) {
  uint64_t until = lab_now_us() + wait;

  for (;;) {
    json *said = drop_hear(s, until);
    int same = said != NULL && strcmp(json_str(said, "say", ""), word) == 0;
    int waits = said != NULL && strcmp(json_str(said, "say", ""), "wait") == 0;

    json_free(said);

    if (!waits) {
      return same;
    }
  }
}

static void put_offer(lab_text *out, const wire_object *o) {
  char seal[65];

  drop_seal(o->root, o->meta, seal);
  lab_puts(out, "{\"say\":\"offer\",\"remember\":false,\"items\":[{\"name\":");
  json_quote(out, o->name);
  lab_printf(out, ",\"bytes\":%llu,\"files\":1,\"seal\":\"%s\"}]}", (unsigned long long)o->size, seal);
}

static int offer(wire_session *s, const wire_object *o) {
  lab_text text = { NULL, 0u, 0u };

  put_offer(&text, o);

  int rc = say(s, text.data);

  lab_text_free(&text);

  return rc;
}

static int say_link(wire_session *s, const wire_link *link) {
  lab_text text = { NULL, 0u, 0u };
  lab_text words = { NULL, 0u, 0u };

  link_write(&text, link);
  lab_puts(&words, "{\"say\":\"links\",\"links\":[");
  json_quote(&words, text.data);
  lab_puts(&words, "]}");

  int rc = say(s, words.data);

  lab_text_free(&text);
  lab_text_free(&words);

  return rc;
}

static void unready(victim *v) { (void)lab_format(v->detail, sizeof(v->detail), "a conversation could not be begun"); }

/* A box */

static void other_code(victim *v) {
  char code[DROP_CODE_LONG + 1u];
  char place[65];
  wire_session s;

  drop_code(&v->random, code);
  drop_place(code, place);
  v->sent++;

  int fd = net_connect(v->port, soon());

  v->given += fd >= 0 && session_call(&s, fd, place, CAPS_PLAIN, NULL, soon()) == 0;
  net_close(fd);
}

static void wrong_way(victim *v) {
  static const char *const WAYS[] = { "take", "meet", "", "steal" };

  for (uint32_t i = 0u; i < LAB_COUNT(WAYS); ++i) {
    wire_session s;

    v->sent++;

    if (come(v->port, v->place, WAYS[i], 0, &s) == 0) {
      v->given++;
      net_close(s.fd);
    }
  }
}

/* A number that is chosen after the other one was seen could be made to give any six digits */
static void false_number(victim *v) {
  wire_session s;

  if (come(v->port, v->place, "give", 1, &s) != 0) {
    unready(v);

    return;
  }

  v->sent++;
  (void)offer(&s, v->object);
  v->given += hears(&s, "yes", SOON);
  net_close(s.fd);
}

static void lying_offers(victim *v) {
#define SEAL "\"seal\":\"abababababababababababababababababababababababababababababababab\""
  static const char *const ITEMS[] = {
    "{}", "{\"say\":\"offer\"}", "{\"say\":\"offer\",\"items\":{}}", "{\"say\":\"offer\",\"items\":[]}", "{\"say\":\"offer\",\"items\":[1]}",
    "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":1,\"files\":1}]}", "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":1,\"files\":1,\"seal\":\"short\"}]}",
    "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":-1,\"files\":1," SEAL "}]}", "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":1,\"files\":0," SEAL "}]}",
    "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":1,\"files\":99999999," SEAL "}]}",
    "{\"say\":\"offer\",\"items\":[{\"name\":\"a\",\"bytes\":99999999999999999999999,\"files\":1," SEAL "}]}", "{\"say\":\"links\",\"links\":[\"pudn://\"]}"
  };
  lab_text many = { NULL, 0u, 0u };

  lab_puts(&many, "{\"say\":\"offer\",\"items\":[");

  for (uint32_t i = 0u; i < 33u; ++i) {
    lab_printf(&many, "%s{\"name\":\"a\",\"bytes\":1,\"files\":1," SEAL "}", i > 0u ? "," : "");
  }

  lab_puts(&many, "]}");

  for (uint32_t i = 0u; i <= LAB_COUNT(ITEMS); ++i) {
    wire_session s;

    if (come(v->port, v->place, "give", 0, &s) == 0) {
      v->sent++;
      (void)say(&s, i < LAB_COUNT(ITEMS) ? ITEMS[i] : many.data);

      if (hears(&s, "yes", LAB_SECOND)) {
        v->given++;
        (void)lab_format(v->detail, sizeof(v->detail), "offer %u was taken", i);
      }

      net_close(s.fd);
    }
  }

  lab_text_free(&many);
#undef SEAL
}

/* The link is for something else than what the person agreed to */
static void other_link(victim *v) {
  wire_session s;
  wire_link link;

  object_link(v->object, &link);
  sha256_hex("something else", 14u, link.meta);

  if (come(v->port, v->place, "give", 0, &s) != 0 || offer(&s, v->object) != 0 || !hears(&s, "yes", SOON)) {
    unready(v);
    net_close(s.fd);

    return;
  }

  v->sent++;
  (void)say_link(&s, &link);

  json *said = drop_hear(&s, soon());

  v->given += said != NULL && (strcmp(json_str(said, "say", ""), "moving") == 0 || strcmp(json_str(said, "say", ""), "done") == 0);
  json_free(said);
  net_close(s.fd);
}

/* A web address in the link would make the taker ask for whatever its own network holds */
static void web_address(victim *v) {
  wire_session s;
  wire_link link;
  uint16_t port = 0u;
  int trap = net_listen(0u, &port);

  object_link(v->object, &link);
  link.web_count = 1u;
  (void)lab_format(link.webs[0], WIRE_ENDPOINT, "http://127.0.0.1:%u/secret", port);

  if (come(v->port, v->place, "give", 0, &s) != 0 || offer(&s, v->object) != 0 || !hears(&s, "yes", SOON)) {
    unready(v);
  } else {
    v->sent++;
    (void)say_link(&s, &link);

    int caught = net_accept(trap, soon());

    v->given += caught >= 0;
    net_close(caught);
  }

  net_close(s.fd);
  net_close(trap);
}

static void endless_message(victim *v) {
  uint8_t piece[1801];
  wire_session s;
  uint32_t went = 0u;

  memset(piece, 'a', sizeof(piece));
  piece[0] = 1u;

  if (come(v->port, v->place, v->invite[0] != '\0' && strstr(v->invite, "circle=1") != NULL ? "meet" : "give", 0, &s) != 0) {
    unready(v);

    return;
  }

  while (went < 8000u && session_send(&s, KIND_DROP, piece, sizeof(piece), soon()) == 0) {
    ++went;
  }

  v->sent += went > 0u;
  v->given += went == 8000u; /* 14 MB of one message were read */
  net_close(s.fd);
}

/* Good messages with something in them changed */
static void changed_messages(victim *v, const char *way, const char *good) {
  size_t len = strlen(good);
  char *text = (char *)lab_alloc(len + 1u, 1u);
  uint32_t failed = 0u;

  for (uint32_t i = 0u; i < 120u && failed < 5u; ++i) {
    wire_session s;
    char why[160];

    if (come(v->port, v->place, way, 0, &s) != 0) {
      ++failed;
      continue;
    }

    memcpy(text, good, len + 1u);

    for (uint32_t k = 1u + lab_random_below(&v->random, 4u); k > 0u; --k) {
      text[lab_random_below(&v->random, (uint32_t)len)] = (char)lab_random_below(&v->random, 256u);
    }

    size_t cut = i % 3u == 0u ? 1u + lab_random_below(&v->random, (uint32_t)len) : len;
    json *still = json_read(text, cut, why);

    v->sent++;
    (void)drop_say(&s, text, cut, soon());

    /* Some changes leave a message that is as good as before; an answer to anything else is one too many */
    v->given += still == NULL && (hears(&s, strcmp(way, "give") == 0 ? "yes" : "circle", 100u * LAB_MS));
    json_free(still);
    net_close(s.fd);
  }

  lab_free(text);
}

static void changed_offers(victim *v) {
  lab_text good = { NULL, 0u, 0u };

  put_offer(&good, v->object);
  changed_messages(v, "give", good.data);
  lab_text_free(&good);
}

/* People who come, greet, and then say nothing. When they are gone the next one must be heard. */
static void silent_guests(victim *v) {
  wire_session s[GUESTS];

  for (uint32_t i = 0u; i < GUESTS; ++i) {
    v->sent++;
    (void)come(v->port, v->place, "give", 0, &s[i]);
  }

  for (uint32_t i = 0u; i < GUESTS; ++i) {
    net_close(s[i].fd);
  }
}

/* A circle */

static int say_here(wire_session *s, const char *name, const char *address) {
  lab_text text = { NULL, 0u, 0u };

  lab_puts(&text, "{\"say\":\"here\",\"self\":{\"device\":\"phone\",\"name\":");
  json_quote(&text, name);
  lab_puts(&text, ",\"address\":");
  json_quote(&text, address);
  lab_puts(&text, "}}");

  int rc = say(s, text.data);

  lab_text_free(&text);

  return rc;
}

/* The next list of who is there; NULL when none comes */
static json *next_list(wire_session *s, uint64_t wait) {
  uint64_t until = lab_now_us() + wait;

  for (;;) {
    json *said = drop_hear(s, until);

    if (said == NULL || strcmp(json_str(said, "say", ""), "circle") == 0) {
      return said;
    }

    json_free(said);
  }
}

static json *join(uint16_t port, const char *place, const char *name, const char *address, wire_session *s) {
  json *list = come(port, place, "meet", 0, s) == 0 && say_here(s, name, address) == 0 ? next_list(s, SOON) : NULL;

  if (list == NULL) {
    net_close(s->fd);
    s->fd = -1;
  }

  return list;
}

static void own_address(lab_random *random, char out[64]) {
  char code[DROP_CODE_LONG + 1u];

  drop_code(random, code);
  (void)lab_format(out, 64u, "pudn://drop/v1/%s", code);
}

/* The address under which a device with this code is listed, or that of the first when code is NULL */
static const char *listed(const json *list, const char *address) {
  const json *devices = json_get(list, "devices");
  drop_invite wanted;
  drop_invite seen;

  if (address != NULL && drop_read(address, &wanted) != 0) {
    return NULL;
  }

  for (const json *d = devices != NULL ? devices->first : NULL; d != NULL; d = d->next) {
    const char *link = json_str(d, "address", "");

    if (drop_read(link, &seen) == 0 && (address == NULL || strcmp(seen.code, wanted.code) == 0)) {
      return link;
    }
  }

  return NULL;
}

/* A member knows the addresses of the others, and claims one of them */
static void taken_place(victim *v) {
  char hers[64];
  char ours[64];
  wire_session ana;
  wire_session thief;
  wire_session last;

  own_address(&v->random, hers);
  own_address(&v->random, ours);

  json *list = join(v->port, v->place, "Ana", hers, &ana);

  if (list == NULL) {
    unready(v);

    return;
  }

  json_free(list);
  v->sent++;
  list = join(v->port, v->place, "Ana", hers, &thief);
  v->given += list != NULL;
  json_free(list);
  net_close(thief.fd);

  /* What the thief leaves behind must not take the real one along */
  (void)say_here(&ana, "Ana", hers);
  list = join(v->port, v->place, "Last", ours, &last);

  if (list == NULL || listed(list, hers) == NULL) {
    v->given++;
    (void)lab_format(v->detail, sizeof(v->detail), "the device whose place was claimed is not listed any more");
  }

  json_free(list);
  net_close(last.fd);
  net_close(ana.fd);
}

static void keeper_place(victim *v) {
  char ours[64];
  wire_session s;
  wire_session thief;

  own_address(&v->random, ours);

  json *list = join(v->port, v->place, "Guest", ours, &s);
  const char *keeper = list != NULL ? listed(list, NULL) : NULL;

  if (keeper == NULL) {
    unready(v);
  } else {
    v->sent++;

    json *got = join(v->port, v->place, "Keeper", keeper, &thief);

    v->given += got != NULL;
    json_free(got);
    net_close(thief.fd);
  }

  json_free(list);
  net_close(s.fd);
}

static void changed_place(victim *v) {
  char first[64];
  char second[64];
  char ours[64];
  wire_session s;
  wire_session last;

  own_address(&v->random, first);
  own_address(&v->random, second);
  own_address(&v->random, ours);

  json *list = join(v->port, v->place, "Fickle", first, &s);

  if (list == NULL) {
    unready(v);

    return;
  }

  json_free(list);
  v->sent++;
  (void)say_here(&s, "Fickle", second);
  lab_sleep_us(LAB_SECOND);
  list = join(v->port, v->place, "Last", ours, &last);
  v->given += list != NULL && listed(list, second) != NULL;
  json_free(list);
  net_close(last.fd);
  net_close(s.fd);
}

static void strange_devices(victim *v) {
  static const char *const SELVES[] = {
    "1", "[]", "{}", "{\"name\":\"a\",\"device\":\"phone\"}", "{\"address\":\"\"}", "{\"address\":\"pudn://drop/v1/\"}", "{\"address\":\"pudn://drop/v1/7K2M9QX4TB04\"}",
    "{\"address\":\"pudn://drop/v1/0123456789ABCDEFGHJKMNPQRN\"}", "{\"address\":7}"
  };

  for (uint32_t i = 0u; i < LAB_COUNT(SELVES); ++i) {
    wire_session s;
    char text[256];

    (void)lab_format(text, sizeof(text), "{\"say\":\"here\",\"self\":%s}", SELVES[i]);

    if (come(v->port, v->place, "meet", 0, &s) == 0) {
      v->sent++;
      (void)say(&s, text);

      json *list = next_list(&s, LAB_SECOND);

      if (list != NULL) {
        v->given++;
        (void)lab_format(v->detail, sizeof(v->detail), "device %u was let in", i);
      }

      json_free(list);
      net_close(s.fd);
    }
  }
}

static void changed_devices(victim *v) {
  char address[64];
  char good[256];

  own_address(&v->random, address);
  (void)lab_format(good, sizeof(good), "{\"say\":\"here\",\"self\":{\"device\":\"phone\",\"name\":\"Mallory\",\"address\":\"%s\"}}", address);
  changed_messages(v, "meet", good);
}

static void circle_crowd(victim *v) {
  wire_session s[CROWD];
  uint32_t in = 0u;

  for (uint32_t i = 0u; i < CROWD; ++i) {
    char address[64];

    own_address(&v->random, address);
    v->sent++;

    if (come(v->port, v->place, "meet", 0, &s[i]) == 0) {
      (void)say_here(&s[i], "One of many", address);
    }
  }

  for (uint32_t i = 0u; i < CROWD; ++i) {
    json *list = s[i].fd >= 0 ? next_list(&s[i], SOON) : NULL;

    in += list != NULL;
    json_free(list);
  }

  for (uint32_t i = 0u; i < CROWD; ++i) {
    net_close(s[i].fd);
  }

  v->given += in > CIRCLE_MOST ? in - CIRCLE_MOST : 0u;
  (void)lab_format(v->detail, sizeof(v->detail), "%u of %u were let in", in, CROWD);
}

static uint32_t count_lists(wire_session *s) {
  uint32_t count = 0u;

  for (json *list = next_list(s, LAB_SECOND); list != NULL; list = next_list(s, LAB_SECOND)) {
    json_free(list);
    ++count;
  }

  return count;
}

/* Every change is told to everybody, so one who changes all the time must not make the keeper shout */
static void restless_device(victim *v) {
  char quiet[64];
  char loud[64];
  wire_session one;
  wire_session two;
  uint32_t lists[2];

  own_address(&v->random, quiet);
  own_address(&v->random, loud);

  json *first = join(v->port, v->place, "Quiet", quiet, &one);
  json *second = first != NULL ? join(v->port, v->place, "Loud", loud, &two) : NULL;

  if (second == NULL) {
    unready(v);
  } else {
    uint64_t from = lab_now_us();

    for (uint32_t i = 0u; i < 3000u; ++i) {
      char name[32];

      (void)lab_format(name, sizeof(name), "Loud %u", i);

      if (say_here(&two, name, loud) != 0) {
        break;
      }

      v->sent++;
      lab_sleep_us(LAB_MS);
    }

    lists[0] = count_lists(&one);
    lists[1] = count_lists(&two);

    uint64_t most = (lab_now_us() - from) / ROSTER_GAP + 3u;

    v->given += lists[0] > most || lists[1] > most;
    (void)lab_format(v->detail, sizeof(v->detail), "the others were told %u times, and itself %u", lists[0], lists[1]);
    net_close(two.fd);
  }

  json_free(first);
  json_free(second);
  net_close(one.fd);
}

int sending_serves(uint16_t port, const char *place, victim_kind kind, const wire_object *object, uint64_t deadline) {
  lab_random random = lab_random_from(lab_now_us(), "somebody honest");
  int ok = 0;

  while (!ok && lab_now_us() < deadline) {
    wire_session s = { .fd = -1 };

    if (kind == VICTIM_CIRCLE) {
      char address[64];

      own_address(&random, address);

      json *list = join(port, place, "Honest", address, &s);

      ok = list != NULL && listed(list, NULL) != NULL;
      json_free(list);
    } else {
      ok = come(port, place, "give", 0, &s) == 0 && offer(&s, object) == 0 && hears(&s, "yes", SOON);
    }

    net_close(s.fd);
    lab_sleep_us(ok ? 0u : 200u * LAB_MS);
  }

  return ok;
}

const lab_attack SENDING_ATTACKS[] = {
  { "drop-other-code", "a call with another code", VICTIM_BOX, other_code, NULL },
  { "drop-wrong-way", "callers who want something else", VICTIM_BOX, wrong_way, NULL },
  { "drop-false-number", "a number other than the one promised", VICTIM_BOX, false_number, NULL },
  { "drop-lying-offers", "offers that break a rule", VICTIM_BOX, lying_offers, NULL },
  { "drop-changed-offers", "good offers with bytes changed", VICTIM_BOX, changed_offers, NULL },
  { "drop-other-link", "a link for something else than was agreed", VICTIM_BOX, other_link, NULL },
  { "drop-web-address", "a link that sends the taker to its own network", VICTIM_BOX, web_address, NULL },
  { "drop-endless-message", "a message without an end", VICTIM_BOX, endless_message, NULL },
  { "drop-silent-guests", "60 guests who greet and say nothing", VICTIM_BOX, silent_guests, NULL },
  { "circle-other-code", "a call with another code", VICTIM_CIRCLE, other_code, NULL },
  { "circle-taken-place", "a member that claims to be another one", VICTIM_CIRCLE, taken_place, NULL },
  { "circle-keeper-place", "a member that claims to be the keeper", VICTIM_CIRCLE, keeper_place, NULL },
  { "circle-changed-place", "a member that becomes another device", VICTIM_CIRCLE, changed_place, NULL },
  { "circle-strange-devices", "devices without a usable address", VICTIM_CIRCLE, strange_devices, NULL },
  { "circle-changed-devices", "good devices with bytes changed", VICTIM_CIRCLE, changed_devices, NULL },
  { "circle-crowd", "more devices than a circle holds", VICTIM_CIRCLE, circle_crowd, NULL },
  { "circle-restless-device", "a device that changes 3,000 times", VICTIM_CIRCLE, restless_device, NULL },
  { "circle-endless-message", "a message without an end", VICTIM_CIRCLE, endless_message, NULL }
};
const uint32_t SENDING_ATTACK_COUNT = LAB_COUNT(SENDING_ATTACKS);
