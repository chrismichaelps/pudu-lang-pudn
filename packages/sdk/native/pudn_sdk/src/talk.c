/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * One conversation over a line that both ends proved the same meeting place on.
 * The caller greets and commits to a number, the host answers with its own, and
 * the caller shows the first; six digits made of both and of the keys of the
 * line are the same at both ends only when nobody sits in between. The giver
 * then tells what there is, the taker answers, and only a yes is given the
 * links, which the taker follows as it follows any other.
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "drop.h"

#define PIECE_BYTES 1800u           /* With its mark it fits the first request of a session */
#define MESSAGE_BYTES (64u * 1024u)
#define HEAR_MS 20000u
#define STILL_MS 5000u              /* How often the one who waits is told so */
#define ASK_MS (10u * 60u * 1000u)
#define TELL_MS 1000u
#define ROSTER_MS 500u              /* Between two tellings of who is there */
#define NONCE_HEX 64u
#define FROM_AFAR "8.0.0.1"         /* Stands for a giver we cannot see: such a one may name public addresses only */

typedef struct {
  pudn_session *session;
  sdk_drop *drop;
  sdk_guest *guest;
  pudn_secure_conn *conn;
  sdk_pass pass;
  int hosts;
  int relayed;
  int gives;
  int known;                        /* They are a contact already */
  int trusted;
  int remember_theirs;
  char pair[65];
  pudn_parsed_uri theirs;           /* Relays they can be met at */
  pudn_parsed_uri lent;             /* Relays we met at that are not ours */
  uint32_t lent_told;               /* One bit for each that somebody else named */
  char reason[96];
} talk;

typedef struct {
  char *text;
  pudn_json_doc *doc;
  const pudn_json_node *root;
  const char *says;
} message;

static void message_free(message *m) {
  pudn_json_free(m->doc);
  free(m->text);
  memset(m, 0, sizeof(*m));
}

static int32_t is_over(void *user) {
  const talk *t = (const talk *)user;

  pthread_mutex_lock(&t->session->drops->lock);

  int closed = t->drop != NULL && t->drop->state == DROP_CLOSED;

  pthread_mutex_unlock(&t->session->drops->lock);

  return closed || atomic_load(&t->session->stopping);
}

static int say(talk *t, pudn_buf *b) {
  uint8_t piece[PIECE_BYTES + 1u];
  int ok = !b->failed && b->len <= MESSAGE_BYTES;

  for (size_t at = 0u; ok && at < b->len;) {
    size_t take = b->len - at < PIECE_BYTES ? b->len - at : PIECE_BYTES;

    memcpy(piece + 1, b->data + at, take);
    at += take;
    piece[0] = at < b->len ? 1u : 0u;
    ok = pudn_secure_send_frame(t->conn, PUDN_WIRE_DROP, piece, take + 1u) == PUDN_PLAYER_OK;
  }

  pudn_buf_free(b);

  return ok;
}

static int say_word(talk *t, const char *word) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  pudn_buf_printf(&b, "{\"say\":\"%s\"}", word);

  return say(t, &b);
}

static int read_message(message *m, pudn_buf *text) {
  m->text = text->data;
  m->doc = text->failed || text->data == NULL ? NULL : pudn_json_parse(text->data, text->len);
  m->root = m->doc != NULL ? pudn_json_root(m->doc) : NULL;
  m->says = m->root != NULL && m->root->kind == PUDN_JSON_OBJECT ? pudn_json_str(m->doc, m->root, "say") : NULL;

  if (m->says == NULL) {
    message_free(m);
  }

  return m->says != NULL;
}

/* 1 when something came, 0 when the time is up, -1 when the talk is over */
static int listen_for(talk *t, uint32_t wait_ms) {
  uint64_t until = sdk_now_ms() + wait_ms;

  for (;;) {
    struct pollfd pfd = { t->conn->fd, POLLIN, 0 };
    uint64_t now = sdk_now_ms();

    if (is_over(t)) {
      return -1;
    }

    if (now >= until) {
      return 0;
    }

    uint64_t left = until - now;

    if (poll(&pfd, 1u, left < SDK_TICK_MS ? (int)left : SDK_TICK_MS) > 0) {
      return 1;
    }
  }
}

static int hear(talk *t, message *m) {
  uint8_t piece[PIECE_BYTES + 1u];
  pudn_buf text = { NULL, 0u, 0u, 0 };
  int more = 1;
  int ok = listen_for(t, HEAR_MS) == 1;

  memset(m, 0, sizeof(*m));
  pudn_net_set_deadline(HEAR_MS, is_over, t);

  while (ok && more) {
    uint8_t kind = 0u;
    size_t len = 0u;

    ok = pudn_secure_recv_frame(t->conn, &kind, piece, sizeof(piece), &len) == PUDN_PLAYER_OK && kind == PUDN_WIRE_DROP &&
         len > 1u && piece[0] <= 1u && text.len + len <= MESSAGE_BYTES;

    if (ok) {
      more = piece[0] == 1u;
      pudn_buf_put(&text, (const char *)piece + 1, len - 1u);
    }
  }

  pudn_net_set_deadline(0u, NULL, NULL);
  sdk_gate_asked(&t->session->gate, t->pass, sdk_now_ms());

  if (!ok) {
    pudn_buf_free(&text);

    return 0;
  }

  return read_message(m, &text);
}

/* Wait for one word; whoever still decides says so now and then */
static talk_end hear_word(talk *t, const char *word, message *m) {
  uint64_t until = sdk_now_ms() + ASK_MS + HEAR_MS;

  while (sdk_now_ms() < until && hear(t, m)) {
    if (strcmp(m->says, word) == 0) {
      return TALK_PASSED;
    }

    talk_end end = strcmp(m->says, "no") == 0 ? TALK_DECLINED : strcmp(m->says, "refused") == 0 ? TALK_REFUSED : TALK_PASSED;

    if (end == TALK_REFUSED) {
      sdk_text_clean(t->reason, sizeof(t->reason), pudn_json_str(m->doc, m->root, "why"), 0);
    }

    int still = strcmp(m->says, "wait") == 0;

    message_free(m);

    if (end != TALK_PASSED || !still) {
      return end != TALK_PASSED ? end : TALK_BROKEN;
    }
  }

  return TALK_BROKEN;
}

static void seal(const char *root_hex, const char *meta_hex, char out[65]) {
  char text[192];
  int len = snprintf(text, sizeof(text), "PUDN-DROP-SEAL-V1|%s|%s", root_hex, meta_hex);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, out);
}

/*
 * Whether this device may be sent to an address by the one we talk with. A name
 * passes, because where it leads is judged when it is dialled.
 */
static int may_send_us(const talk *t, const char *address, int is_relay) {
  pudn_endpoint teller, ep;
  uint8_t ip[16];

  if (t->relayed || pudn_net_address(t->conn->fd, 1, &teller) != PUDN_PLAYER_OK) {
    snprintf(teller.host, sizeof(teller.host), "%s", FROM_AFAR);
  }

  if (pudn_endpoint_parse(address, &ep) != PUDN_PLAYER_OK) {
    return 0;
  }

  if (is_relay) {
    int met = sdk_relay_is_ours(t->session, address);

    for (uint32_t i = 0u; i < t->lent.relay_count; ++i) {
      met = met || ((t->lent_told >> i & 1u) == 0u && strcmp(t->lent.relays[i], address) == 0);
    }

    if (met || !pudn_net_ip(ep.host, ip)) {
      return 1;
    }
  }

  return pudn_net_may_dial(teller.host, ep.host);
}

static void set_state(talk *t, guest_state state) {
  pthread_mutex_lock(&t->session->drops->lock);
  t->guest->state = state;
  pthread_mutex_unlock(&t->session->drops->lock);
}

/* Leave the decision to the person here, and tell the other end that it takes a while */
static talk_end ask_person(talk *t) {
  uint64_t until = sdk_now_ms() + ASK_MS;
  uint64_t told = sdk_now_ms();
  guest_answer answer = ANSWER_NONE;

  set_state(t, GUEST_ASKING);

  while (answer == ANSWER_NONE) {
    if (listen_for(t, SDK_TICK_MS) != 0) {
      return TALK_BROKEN; /* Nothing is due from them, so they left */
    }

    if (sdk_now_ms() >= until) {
      return TALK_DECLINED;
    }

    if (sdk_now_ms() - told >= STILL_MS) {
      told = sdk_now_ms();
      sdk_gate_asked(&t->session->gate, t->pass, told);

      if (!say_word(t, "wait")) {
        return TALK_BROKEN;
      }
    }

    pthread_mutex_lock(&t->session->drops->lock);
    answer = t->guest->answer;
    pthread_mutex_unlock(&t->session->drops->lock);
  }

  set_state(t, GUEST_WAITING);

  return answer == ANSWER_YES ? TALK_PASSED : TALK_DECLINED;
}

static int will_remember(const talk *t) {
  pthread_mutex_lock(&t->session->drops->lock);

  int will = !t->known && (t->drop->remember || t->guest->remember);

  pthread_mutex_unlock(&t->session->drops->lock);

  return will;
}

static void remember(talk *t) {
  pthread_mutex_lock(&t->session->drops->lock);

  if (!t->known && t->remember_theirs && (t->drop->remember || t->guest->remember)) {
    t->known = drop_remember(t->drop, t->guest, t->pair, &t->theirs, &t->lent, t->lent_told);
  }

  pthread_mutex_unlock(&t->session->drops->lock);
}

/* Giving */

static sdk_object *gift(const talk *t, uint32_t index) {
  char id[PUDN_SDK_ID_BYTES] = "";

  pthread_mutex_lock(&t->session->drops->lock);

  if (index < t->drop->object_count) {
    memcpy(id, t->drop->objects[index], sizeof(id));
  }

  pthread_mutex_unlock(&t->session->drops->lock);

  return id[0] != '\0' ? sdk_object_find(t->session, id) : NULL;
}

/* 1 when known, 0 when still being read, -1 when there will be nothing, -2 when its name hides something */
static int read_gift(sdk_object *o, drop_item *item) {
  pthread_mutex_lock(&o->lock);

  int state = o->desc != NULL ? 1 : o->removed || o->state == PUDN_STATE_ERROR || o->paused ? -1 : 0;

  if (state == 1) {
    sdk_text_clean(item->name, sizeof(item->name), o->desc->name, 0);
    memcpy(item->object, o->id, sizeof(item->object));
    item->bytes = o->desc->total_bytes;
    item->files = o->desc->file_count;
    seal(o->link.root_hex, o->link.meta_hex, item->seal);
    state = strcmp(item->name, o->desc->name) == 0 ? 1 : -2; /* Whoever takes it would refuse it */
  }

  pthread_mutex_unlock(&o->lock);

  return state;
}

/* A file that was only just chosen is still being read */
static talk_end prepare(talk *t, uint32_t count) {
  uint64_t told = sdk_now_ms();
  drop_item *items = (drop_item *)calloc((size_t)count + 1u, sizeof(*items));
  talk_end end = items != NULL ? TALK_PASSED : TALK_BROKEN;

  for (uint32_t i = 0u; end == TALK_PASSED && i < count;) {
    sdk_object *o = gift(t, i);
    int state = o != NULL ? read_gift(o, &items[i]) : -1;

    if (o != NULL) {
      sdk_object_release(o);
    }

    if (state < 0) {
      snprintf(t->reason, sizeof(t->reason), "%s", state == -2 ? "The name of a file holds hidden marks. Rename it first." : "What was to be sent is gone.");
      end = TALK_REFUSED;
    } else if (state > 0) {
      ++i;
    } else if (listen_for(t, SDK_TICK_MS) != 0) {
      end = TALK_BROKEN;
    } else if (sdk_now_ms() - told >= STILL_MS) {
      told = sdk_now_ms();
      end = say_word(t, "wait") ? TALK_PASSED : TALK_BROKEN;
    }
  }

  if (end != TALK_PASSED) {
    free(items);

    return end;
  }

  pthread_mutex_lock(&t->session->drops->lock);
  free(t->guest->items);
  t->guest->items = items;
  t->guest->item_count = count;
  pthread_mutex_unlock(&t->session->drops->lock);

  return TALK_PASSED;
}

static int say_offer(talk *t) {
  pudn_buf b = { NULL, 0u, 0u, 0 };
  int keep = will_remember(t);

  pthread_mutex_lock(&t->session->drops->lock);
  pudn_buf_printf(&b, "{\"say\":\"offer\",\"remember\":%s,\"items\":[", keep ? "true" : "false");

  for (uint32_t i = 0u; i < t->guest->item_count; ++i) {
    const drop_item *item = &t->guest->items[i];

    pudn_buf_text(&b, i > 0u ? ",{\"name\":" : "{\"name\":");
    pudn_buf_json(&b, item->name);
    pudn_buf_printf(&b, ",\"bytes\":%llu,\"files\":%u,\"seal\":\"%s\"}", (unsigned long long)item->bytes, item->files, item->seal);
  }

  pudn_buf_text(&b, "]");

  if (t->drop->note != NULL) {
    pudn_buf_text(&b, ",\"note\":");
    pudn_buf_json(&b, t->drop->note);
  }

  pudn_buf_text(&b, "}");
  pthread_mutex_unlock(&t->session->drops->lock);

  return say(t, &b);
}

/* The links let the taker in, so they are the last thing told */
static int say_links(talk *t, uint32_t count) {
  pudn_buf b = { NULL, 0u, 0u, 0 };
  int ok = 1;

  pudn_buf_text(&b, "{\"say\":\"links\",\"links\":[");

  for (uint32_t i = 0u; ok && i < count; ++i) {
    sdk_object *o = gift(t, i);
    pudn_parsed_uri link;
    pudn_buf text = { NULL, 0u, 0u, 0 };

    ok = o != NULL;

    if (ok) {
      for (uint32_t k = 0u; k < t->lent.relay_count; ++k) {
        sdk_object_lend(o, t->lent.relays[k], (int)(t->lent_told >> k & 1u));
      }

      pthread_mutex_lock(&o->lock);
      link = o->link;
      pthread_mutex_unlock(&o->lock);
      sdk_object_ways(o, &link);
      link.source_count = 0u;
      sdk_object_release(o);
      ok = pudn_link_format(&link, &text) == PUDN_PLAYER_OK;
      pudn_buf_text(&b, i > 0u ? "," : "");
      pudn_buf_json(&b, ok ? text.data : "");
    }

    pudn_buf_free(&text);
  }

  pudn_buf_text(&b, "]}");
  (void)sdk_persist_save(t->session); /* Or a restart would forget where they look for it */

  if (!ok) {
    pudn_buf_free(&b);

    return 0;
  }

  return say(t, &b);
}

/* They have the links, so whatever happens now it was passed on */
static void watch_taker(talk *t) {
  message m;
  int known = 0;

  set_state(t, GUEST_MOVING);

  while (hear(t, &m)) {
    int done = strcmp(m.says, "done") == 0;
    uint64_t moved = 0u;

    if (!known) {
      remember(t);
      known = 1;
    }

    (void)pudn_json_u64(m.doc, m.root, "bytes", &moved);
    pthread_mutex_lock(&t->session->drops->lock);
    t->guest->moved = moved;
    t->guest->state = done ? GUEST_DELIVERED : GUEST_MOVING;
    pthread_mutex_unlock(&t->session->drops->lock);
    message_free(&m);

    if (done) {
      return;
    }
  }

  set_state(t, GUEST_PASSED);
}

static talk_end give(talk *t) {
  message m;

  pthread_mutex_lock(&t->session->drops->lock);

  uint32_t count = t->drop->object_count;
  int confirm = t->drop->confirm && !t->known;

  pthread_mutex_unlock(&t->session->drops->lock);
  set_state(t, GUEST_WAITING);

  talk_end end = prepare(t, count);

  if (end == TALK_PASSED && confirm) {
    end = ask_person(t);
  }

  if (end == TALK_DECLINED) {
    (void)say_word(t, "no");
  }

  if (end != TALK_PASSED) {
    return end;
  }

  if (!say_offer(t)) {
    return TALK_BROKEN;
  }

  end = hear_word(t, "yes", &m);

  if (end != TALK_PASSED) {
    return end;
  }

  t->remember_theirs = pudn_json_bool(m.doc, m.root, "remember", 0);
  message_free(&m);

  return say_links(t, count) ? TALK_PASSED : TALK_BROKEN;
}

/* Taking */

static int read_offer(talk *t, const message *m) {
  const pudn_json_node *list = pudn_json_get(m->doc, m->root, "items");
  const char *note = pudn_json_str(m->doc, m->root, "note");

  if (list == NULL || list->kind != PUDN_JSON_ARRAY || list->count > DROP_MOST_ITEMS || (note != NULL && strlen(note) >= DROP_NOTE_BYTES)) {
    return 0;
  }

  drop_item *items = (drop_item *)calloc((size_t)list->count + 1u, sizeof(*items));
  char *text = note != NULL ? (char *)calloc(1u, DROP_NOTE_BYTES) : NULL;
  uint32_t count = 0u;
  int ok = items != NULL && (note == NULL || text != NULL) && (list->count > 0u || note != NULL);

  for (const pudn_json_node *n = ok ? pudn_json_first(m->doc, list) : NULL; ok && n != NULL; n = pudn_json_next(m->doc, n)) {
    uint64_t files = 0u;
    const char *sealed = n->kind == PUDN_JSON_OBJECT ? pudn_json_str(m->doc, n, "seal") : NULL;

    ok = sealed != NULL && pudn_is_digest_hex(sealed, strlen(sealed)) && pudn_json_u64(m->doc, n, "bytes", &items[count].bytes) == PUDN_PLAYER_OK &&
         pudn_json_u64(m->doc, n, "files", &files) == PUDN_PLAYER_OK && files > 0u && files <= PUDN_PLAYER_MAX_BUNDLE_FILES;

    if (ok) {
      sdk_text_clean(items[count].name, sizeof(items[count].name), pudn_json_str(m->doc, n, "name"), 0);
      memcpy(items[count].seal, sealed, sizeof(items[count].seal));
      items[count++].files = (uint32_t)files;
    }
  }

  if (!ok) {
    free(items);
    free(text);

    return 0;
  }

  if (text != NULL) {
    sdk_text_clean(text, DROP_NOTE_BYTES, note, 1);
  }

  t->remember_theirs = pudn_json_bool(m->doc, m->root, "remember", 0);
  pthread_mutex_lock(&t->session->drops->lock);
  free(t->guest->items);
  free(t->guest->note);
  t->guest->items = items;
  t->guest->item_count = count;
  t->guest->note = text;
  pthread_mutex_unlock(&t->session->drops->lock);

  return 1;
}

/* Whether it was decided beforehand that this may come */
static int is_welcome(const talk *t) {
  uint64_t bytes = 0u;
  int fits = 1;

  pthread_mutex_lock(&t->session->drops->lock);

  const sdk_drop *d = t->drop;

  for (uint32_t i = 0u; i < t->guest->item_count; ++i) {
    fits = fits && t->guest->items[i].bytes <= UINT64_MAX - bytes;
    bytes += fits ? t->guest->items[i].bytes : 0u;
  }

  int welcome = t->trusted || (d->take_all && fits && (d->most_bytes == 0u || bytes <= d->most_bytes));

  pthread_mutex_unlock(&t->session->drops->lock);

  return welcome;
}

static uint32_t keep_allowed(const talk *t, char list[][PUDN_NET_ENDPOINT_BYTES], uint32_t count, int are_relays) {
  uint32_t kept = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    if (may_send_us(t, list[i], are_relays)) {
      memmove(list[kept++], list[i], PUDN_NET_ENDPOINT_BYTES);
    }
  }

  return kept;
}

static int32_t take_link(talk *t, const char *text, uint32_t index) {
  pudn_parsed_uri link;
  char id[PUDN_SDK_ID_BYTES];
  char sealed[65];
  char terms[65];

  if (pudn_uri_parse(text, &link) != PUDN_PLAYER_OK || link.meta_hex[0] == '\0') {
    return PUDN_SDK_ERR_ARG;
  }

  link.peer_count = keep_allowed(t, link.peers, link.peer_count, 0);
  link.relay_count = keep_allowed(t, link.relays, link.relay_count, 1);
  link.source_count = 0u; /* A web address could make this device ask for anything on its own network */
  seal(link.root_hex, link.meta_hex, sealed);
  pthread_mutex_lock(&t->session->drops->lock);

  const drop_item *item = &t->guest->items[index];
  int same = strcmp(sealed, item->seal) == 0;

  sdk_terms(item->name, item->bytes, item->files, terms);

  const char *folder = t->guest->folder != NULL ? t->guest->folder : t->drop->folder;
  char *where = folder != NULL ? sdk_strdup(folder) : NULL;

  pthread_mutex_unlock(&t->session->drops->lock);

  int32_t rc = same ? sdk_session_take(t->session, &link, where, terms, id) : PUDN_SDK_ERR_INTEGRITY;

  free(where);

  if (rc == PUDN_SDK_OK) {
    pthread_mutex_lock(&t->session->drops->lock);
    memcpy(t->guest->items[index].object, id, sizeof(id));
    pthread_mutex_unlock(&t->session->drops->lock);
  }

  return rc;
}

static int take_links(talk *t, const message *m) {
  const pudn_json_node *list = pudn_json_get(m->doc, m->root, "links");
  uint32_t count = 0u;
  int ok = list != NULL && list->kind == PUDN_JSON_ARRAY && list->count == t->guest->item_count;

  for (const pudn_json_node *n = ok ? pudn_json_first(m->doc, list) : NULL; ok && n != NULL; n = pudn_json_next(m->doc, n)) {
    ok = n->kind == PUDN_JSON_STRING && take_link(t, n->text, count++) == PUDN_SDK_OK;
  }

  if (!ok) {
    snprintf(t->reason, sizeof(t->reason), "What they sent could not be taken.");
  }

  return ok;
}

/* Adds up what is here; 1 when all of it is, -1 when some of it never will be */
static int measure(const talk *t, uint64_t *bytes) {
  int all = 1;

  *bytes = 0u;

  for (uint32_t i = 0u; i < t->guest->item_count; ++i) {
    pudn_object_info info;

    pthread_mutex_lock(&t->session->drops->lock);

    char id[PUDN_SDK_ID_BYTES];

    memcpy(id, t->guest->items[i].object, sizeof(id));
    pthread_mutex_unlock(&t->session->drops->lock);

    if (pudn_session_info(t->session, id, &info) != PUDN_SDK_OK || info.state == PUDN_STATE_ERROR || info.state == PUDN_STATE_PAUSED) {
      return -1;
    }

    *bytes += info.done_bytes;
    all = all && info.state == PUDN_STATE_SEEDING;
  }

  return all;
}

/* The transfer runs by itself; this only lets the giver see how far it is */
static void report(talk *t) {
  int state = 0;

  set_state(t, GUEST_MOVING);

  while (state == 0) {
    uint64_t bytes = 0u;
    pudn_buf b = { NULL, 0u, 0u, 0 };

    state = measure(t, &bytes);
    pthread_mutex_lock(&t->session->drops->lock);
    t->guest->moved = bytes;

    int crowded = t->session->drops->talks > DROP_MOST_TALKS / 2u;

    pthread_mutex_unlock(&t->session->drops->lock);
    pudn_buf_printf(&b, "{\"say\":\"%s\",\"bytes\":%llu}", state == 1 ? "done" : "moving", (unsigned long long)bytes);

    if (!say(t, &b) || state != 0 || crowded || listen_for(t, TELL_MS) != 0) {
      break;
    }
  }

  set_state(t, state == 1 ? GUEST_DELIVERED : GUEST_PASSED);
}

static talk_end take(talk *t) {
  message m;

  set_state(t, GUEST_WAITING);

  talk_end end = hear_word(t, "offer", &m);

  if (end != TALK_PASSED) {
    return end;
  }

  int ok = read_offer(t, &m);

  message_free(&m);

  if (!ok) {
    return TALK_BROKEN;
  }

  end = is_welcome(t) ? TALK_PASSED : ask_person(t);

  if (end == TALK_DECLINED) {
    (void)say_word(t, "no");
  }

  if (end != TALK_PASSED) {
    return end;
  }

  pudn_buf yes = { NULL, 0u, 0u, 0 };

  pudn_buf_printf(&yes, "{\"say\":\"yes\",\"remember\":%s}", will_remember(t) ? "true" : "false");

  if (!say(t, &yes)) {
    return TALK_BROKEN;
  }

  end = hear_word(t, "links", &m);

  if (end != TALK_PASSED) {
    return end;
  }

  ok = take_links(t, &m);
  message_free(&m);

  if (!ok) {
    return TALK_REFUSED;
  }

  remember(t);

  return TALK_PASSED;
}

/* Being in a circle */

/* Keep of an address what may be told, and make a device of it */
static int read_device(const talk *t, const message *m, const pudn_json_node *node, sdk_device *out) {
  sdk_invite address;
  const char *link = node->kind == PUDN_JSON_OBJECT ? pudn_json_str(m->doc, node, "address") : NULL;

  if (link == NULL || sdk_invite_read(link, &address) != PUDN_SDK_OK || strlen(address.code) != SDK_CODE_LONG) {
    return 0;
  }

  address.hints.peer_count = keep_allowed(t, address.hints.peers, address.hints.peer_count, 0);
  address.hints.relay_count = keep_allowed(t, address.hints.relays, address.hints.relay_count, 1);

  return circle_make(pudn_json_str(m->doc, node, "name"), pudn_json_str(m->doc, node, "device"), &address, out);
}

/* Whether anything leads to a device: its own ways, our relays, or the network around us */
static int can_reach(const talk *t, const sdk_device *device) {
  const pudn_session *s = t->session;
  sdk_invite address;

  if (s->own_relays > 0u || (!s->no_discovery && !s->local_only)) {
    return 1;
  }

  return sdk_invite_read(device->address, &address) == PUDN_SDK_OK && address.hints.peer_count + address.hints.relay_count > 0u;
}

static int say_self(talk *t) {
  pudn_buf b = { NULL, 0u, 0u, 0 };
  sdk_device self;

  for (uint32_t i = 0u; i < t->lent.relay_count; ++i) {
    sdk_object_lend(t->drop->inbox->place, t->lent.relays[i], (int)(t->lent_told >> i & 1u));
  }

  pthread_mutex_lock(&t->session->drops->lock);

  int ok = drop_self(t->drop, &self);

  pthread_mutex_unlock(&t->session->drops->lock);
  pudn_buf_text(&b, "{\"say\":\"here\",\"self\":");
  circle_put(&b, &self);
  pudn_buf_text(&b, "}");

  if (!ok) {
    pudn_buf_free(&b);

    return 0;
  }

  return say(t, &b);
}

/* How many members nothing leads to from this session */
static uint32_t unreachable_members(const talk *t, const sdk_circle *c) {
  uint32_t missing = 0u;

  for (uint32_t i = 0u; i < c->count; ++i) {
    missing += !can_reach(t, &c->devices[i]);
  }

  return missing;
}

/* Everybody but the one who is told, and only those that can be reached */
static int say_circle(talk *t, const char *to, uint32_t *version) {
  pudn_buf b = { NULL, 0u, 0u, 0 };
  sdk_device self;

  pudn_buf_text(&b, "{\"say\":\"circle\",\"devices\":[");
  pthread_mutex_lock(&t->session->drops->lock);

  sdk_circle *c = t->drop->circle;
  const sdk_device *them = circle_find(c, to);
  int reach = them != NULL && can_reach(t, them);
  uint32_t missing = unreachable_members(t, c);
  uint32_t members = c->count;
  int ok = drop_self(t->drop, &self);
  int first = 1;

  *version = c->version;
  c->unreachable = missing;

  if (reach) {
    circle_put(&b, &self);
    first = 0;

    for (uint32_t i = 0u; i < c->count; ++i) {
      if (strcmp(c->devices[i].id, to) != 0 && can_reach(t, &c->devices[i])) {
        if (!first) {
          pudn_buf_text(&b, ",");
        }

        circle_put(&b, &c->devices[i]);
        first = 0;
      }
    }
  }

  pthread_mutex_unlock(&t->session->drops->lock);
  pudn_buf_printf(&b, "],\"unreachable\":%u}", reach ? missing : members);

  if (!ok) {
    pudn_buf_free(&b);

    return 0;
  }

  return say(t, &b);
}

/* A member says who it is; its address is the same for the whole visit */
static int hear_self(talk *t, const message *m, char id[PUDN_SDK_ID_BYTES]) {
  sdk_device device;
  char ours[PUDN_SDK_ID_BYTES];
  const pudn_json_node *self = pudn_json_get(m->doc, m->root, "self");

  if (self == NULL) {
    return 1;
  }

  circle_id(t->drop->inbox->code, ours);

  if (!read_device(t, m, self, &device) || strcmp(device.id, ours) == 0 || (id[0] != '\0' && strcmp(id, device.id) != 0)) {
    return 0;
  }

  pthread_mutex_lock(&t->session->drops->lock);

  /* Members know the addresses of each other, so one that is here belongs to the line that told it first */
  int ok = (id[0] != '\0' || circle_find(t->drop->circle, device.id) == NULL) && circle_add(t->drop->circle, &device);

  pthread_mutex_unlock(&t->session->drops->lock);

  if (ok) {
    memcpy(id, device.id, sizeof(device.id)); /* Only what this line added goes with it */
  }

  return ok;
}

static int hear_circle(talk *t, const message *m) {
  const pudn_json_node *list = pudn_json_get(m->doc, m->root, "devices");
  uint32_t count = 0u;
  uint64_t missing = 0u; /* Those that the keeper cannot reach either */

  if (list == NULL || list->kind != PUDN_JSON_ARRAY || list->count > CIRCLE_MOST_DEVICES ||
      (pudn_json_get(m->doc, m->root, "unreachable") != NULL &&
       (pudn_json_u64(m->doc, m->root, "unreachable", &missing) != PUDN_PLAYER_OK || missing > CIRCLE_MOST_DEVICES))) {
    return 0;
  }

  sdk_device *devices = (sdk_device *)calloc((size_t)list->count + 1u, sizeof(*devices));

  for (const pudn_json_node *n = devices != NULL ? pudn_json_first(m->doc, list) : NULL; n != NULL; n = pudn_json_next(m->doc, n)) {
    count += read_device(t, m, n, &devices[count]) && can_reach(t, &devices[count]);
  }

  if (devices != NULL) {
    pthread_mutex_lock(&t->session->drops->lock);
    circle_replace(t->drop->circle, devices, count, list->count - count + (uint32_t)missing);
    t->drop->circle->here = 1;
    pthread_mutex_unlock(&t->session->drops->lock);
  }

  free(devices);

  return devices != NULL;
}

/*
 * Stay in a circle until the line breaks. The one who keeps it tells who is
 * there after each change, and both ends say now and then that they are here.
 */
static int say_again(talk *t, const char *link) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  pudn_buf_text(&b, "{\"say\":\"again\",\"link\":");
  pudn_buf_json(&b, link);
  pudn_buf_text(&b, "}");

  return say(t, &b);
}

static int hear_again(talk *t, const message *m) {
  const char *link = pudn_json_str(m->doc, m->root, "link");

  if (link == NULL || link[0] == '\0' || strlen(link) >= CIRCLE_ADDRESS_BYTES) {
    return 0;
  }

  pthread_mutex_lock(&t->session->drops->lock);
  snprintf(t->drop->follow, sizeof(t->drop->follow), "%s", link);
  pthread_mutex_unlock(&t->session->drops->lock);

  return 1;
}

static talk_end dwell(talk *t) {
  char id[PUDN_SDK_ID_BYTES] = "";
  uint32_t version = 0u;
  uint32_t turn = t->drop->turn;
  int told = 0;
  int ok = t->hosts || say_self(t);
  uint64_t said = sdk_now_ms();
  uint64_t heard = said;
  uint64_t listed = 0u;

  set_state(t, GUEST_WAITING);

  while (ok) {
    int came = listen_for(t, SDK_TICK_MS);
    uint64_t now = sdk_now_ms();
    message m;
    char again[CIRCLE_ADDRESS_BYTES] = "";
    int moved = 0;
    int cut = 0;

    if (came < 0 || now - heard >= HEAR_MS) {
      break;
    }

    if (came > 0) {
      ok = hear(t, &m);

      if (ok) {
        heard = now;
        ok = t->hosts ? strcmp(m.says, "here") == 0 && hear_self(t, &m, id) :
             strcmp(m.says, "circle") == 0 ? hear_circle(t, &m) :
             strcmp(m.says, "again") == 0 ? hear_again(t, &m) : strcmp(m.says, "here") == 0;
        message_free(&m);

        if (ok && !t->hosts && t->drop->follow[0] != '\0') {
          break;
        }
      }
    }

    pthread_mutex_lock(&t->session->drops->lock);

    int changed = !told || version != t->drop->circle->version;

    moved = t->hosts && t->drop->turn != turn;
    cut = moved && (id[0] == '\0' || strcmp(id, t->drop->gone) == 0);

    if (moved && !cut) {
      snprintf(again, sizeof(again), "%s", t->drop->again);
    }

    pthread_mutex_unlock(&t->session->drops->lock);

    if (cut) {
      break;
    }

    if (moved) {
      (void)say_again(t, again);
      break;
    }

    if (ok && t->hosts && id[0] != '\0' && changed && now - listed >= ROSTER_MS) {
      ok = say_circle(t, id, &version);
      told = 1;
      listed = said = now;
    }

    if (ok && now - said >= STILL_MS) {
      ok = t->hosts ? say_word(t, "here") : say_self(t);
      said = now;
    }
  }

  pthread_mutex_lock(&t->session->drops->lock);

  if (t->hosts) {
    circle_remove(t->drop->circle, id);
  } else {
    t->drop->circle->here = 0;
    t->drop->circle->count = 0u;
    t->drop->circle->unreachable = 0u;
  }

  pthread_mutex_unlock(&t->session->drops->lock);

  return TALK_BROKEN;
}

/* The greeting */

static void put_self(pudn_buf *b, const talk *t) {
  pudn_parsed_uri ways;

  memset(&ways, 0, sizeof(ways));
  sdk_object_ways(t->drop->place, &ways);
  pthread_mutex_lock(&t->session->drops->lock);
  pudn_buf_text(b, ",\"name\":");
  pudn_buf_json(b, t->session->drops->name);
  pthread_mutex_unlock(&t->session->drops->lock);
  pudn_buf_text(b, ",\"relays\":[");

  const pudn_parsed_uri *from = ways.relay_count > 0u ? &ways : &t->lent;

  for (uint32_t i = 0u; i < from->relay_count; ++i) {
    pudn_buf_printf(b, "%s\"%s\"", i > 0u ? "," : "", from->relays[i]);
  }

  pudn_buf_text(b, "]");
}

static void read_them(talk *t, const message *m) {
  const pudn_json_node *list = pudn_json_get(m->doc, m->root, "relays");
  char name[DROP_NAME_BYTES];

  for (const pudn_json_node *n = list != NULL && list->kind == PUDN_JSON_ARRAY ? pudn_json_first(m->doc, list) : NULL;
       n != NULL && t->theirs.relay_count < PUDN_URI_MAX_RELAYS; n = pudn_json_next(m->doc, n)) {
    pudn_endpoint ep;

    if (n->kind == PUDN_JSON_STRING && pudn_endpoint_parse(n->text, &ep) == PUDN_PLAYER_OK) {
      char *slot = t->theirs.relays[t->theirs.relay_count];

      pudn_endpoint_format(&ep, slot);
      t->theirs.relay_count += may_send_us(t, slot, 1) != 0;
    }
  }

  sdk_text_clean(name, sizeof(name), pudn_json_str(m->doc, m->root, "name"), 0);
  pthread_mutex_lock(&t->session->drops->lock);

  sdk_contact *c = t->drop->contact[0] != '\0' ? drop_contact(t->session->drops, t->drop->contact) : NULL;

  if (c != NULL) {
    t->known = 1;
    t->trusted = c->trusted;
    memcpy(name, c->name, sizeof(name));
    memcpy(t->guest->contact, c->id, sizeof(t->guest->contact));

    if (t->theirs.relay_count > 0u) { /* People move, and so do their relays */
      memcpy(c->relays, t->theirs.relays, sizeof(c->relays));
      c->relay_count = t->theirs.relay_count;
      t->session->drops->dirty = 1;
    }
  }

  memcpy(t->guest->name, name, sizeof(name));
  pthread_mutex_unlock(&t->session->drops->lock);
}

static void hex_key(const uint8_t key[32], char out[65]) {
  for (size_t i = 0u; i < 32u; ++i) {
    snprintf(out + 2u * i, 3u, "%02x", key[i]);
  }
}

/* Digest of a label, the keys of the line, and both numbers */
static void derive(const talk *t, const char *label, const char *of_caller, const char *of_host, char out[65]) {
  char text[384];
  char sent[65];
  char received[65];

  hex_key(t->conn->tx_key, sent);
  hex_key(t->conn->rx_key, received);

  int len = snprintf(text, sizeof(text), "%s|%s|%s|%s|%s", label, t->hosts ? received : sent, t->hosts ? sent : received, of_caller, of_host);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, out);
}

static void settle(talk *t, const char *of_caller, const char *of_host) {
  char digest[65];

  derive(t, "PUDN-DROP-CHECK-V1", of_caller, of_host, digest);
  derive(t, "PUDN-DROP-PAIR-V1", of_caller, of_host, t->pair);
  digest[8] = '\0';
  pthread_mutex_lock(&t->session->drops->lock);
  snprintf(t->guest->check, sizeof(t->guest->check), "%06lu", strtoul(digest, NULL, 16) % 1000000ul);
  pthread_mutex_unlock(&t->session->drops->lock);
}

static void commit_to(const char *nonce, char out[65]) {
  char text[96];
  int len = snprintf(text, sizeof(text), "PUDN-DROP-COMMIT-V1|%s", nonce);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, out);
}

static const char *digest_in(const message *m, const char *key) {
  const char *value = pudn_json_str(m->doc, m->root, key);

  return value != NULL && pudn_is_digest_hex(value, strlen(value)) ? value : NULL;
}

static talk_end greet_host(talk *t) {
  char nonce[NONCE_HEX + 1u];
  char commit[65];
  char theirs[65];
  message m;
  pudn_buf b = { NULL, 0u, 0u, 0 };

  if (sdk_random_hex(nonce, NONCE_HEX) != PUDN_SDK_OK) {
    return TALK_BROKEN;
  }

  commit_to(nonce, commit);
  pudn_buf_printf(&b, "{\"say\":\"hello\",\"way\":\"%s\",\"commit\":\"%s\"", drop_way_name(t->drop->way), commit);
  put_self(&b, t);
  pudn_buf_text(&b, "}");

  if (!say(t, &b)) {
    return TALK_BROKEN;
  }

  talk_end end = hear_word(t, "welcome", &m);

  if (end != TALK_PASSED) {
    return end;
  }

  const char *number = digest_in(&m, "number");

  if (number != NULL) {
    memcpy(theirs, number, sizeof(theirs));
    read_them(t, &m);
  }

  message_free(&m);
  pudn_buf_printf(&b, "{\"say\":\"number\",\"number\":\"%s\"}", nonce);

  if (number == NULL || !say(t, &b)) {
    pudn_buf_free(&b);

    return TALK_BROKEN;
  }

  settle(t, nonce, theirs);

  return TALK_PASSED;
}

static talk_end greet_caller(talk *t, const message *hello) {
  char nonce[NONCE_HEX + 1u];
  char commit[65];
  char check[65];
  message m;
  pudn_buf b = { NULL, 0u, 0u, 0 };
  const char *promised = digest_in(hello, "commit");

  if (promised == NULL || sdk_random_hex(nonce, NONCE_HEX) != PUDN_SDK_OK) {
    return TALK_BROKEN;
  }

  memcpy(commit, promised, sizeof(commit));
  read_them(t, hello);
  pudn_buf_printf(&b, "{\"say\":\"welcome\",\"number\":\"%s\"", nonce);
  put_self(&b, t);
  pudn_buf_text(&b, "}");

  if (!say(t, &b)) {
    return TALK_BROKEN;
  }

  talk_end end = hear_word(t, "number", &m);

  if (end != TALK_PASSED) {
    return end;
  }

  const char *shown = digest_in(&m, "number");

  if (shown != NULL) {
    commit_to(shown, check);
    settle(t, shown, nonce);
  }

  int ok = shown != NULL && strcmp(check, commit) == 0;

  message_free(&m);

  return ok ? TALK_PASSED : TALK_BROKEN;
}

/* What the end of a talk means for the guest and for the drop */
static void conclude(talk *t, talk_end end) {
  static const struct { talk_end end; guest_state guest; const char *why; } ENDS[] = {
    { TALK_DECLINED, GUEST_DECLINED, "" }, { TALK_REFUSED, GUEST_FAILED, "" }, { TALK_BROKEN, GUEST_FAILED, "The line broke." }
  };

  pthread_mutex_lock(&t->session->drops->lock);

  sdk_drop *d = t->drop;

  for (size_t i = 0u; i < sizeof(ENDS) / sizeof(ENDS[0]); ++i) {
    if (ENDS[i].end == end) {
      t->guest->state = ENDS[i].guest;
      snprintf(t->guest->error, sizeof(t->guest->error), "%s", t->reason[0] != '\0' ? t->reason : ENDS[i].why);
    }
  }

  if (end == TALK_PASSED && d->uses != DROP_FOREVER) {
    d->uses--;
    t->session->drops->dirty = 1;

    if (d->uses == 0u) {
      drop_end(d, DROP_DONE, NULL);
    }
  } else if (!d->hosts && end == TALK_DECLINED) {
    drop_end(d, DROP_DECLINED, NULL);
  } else if (!d->hosts && end == TALK_REFUSED) {
    drop_end(d, DROP_FAILED, t->reason);
  }

  pthread_mutex_unlock(&t->session->drops->lock);
}

typedef struct {
  drop_way way;
  drop_way other;                   /* What the other end has to want */
  talk_end (*act)(talk *t);
  void (*follow)(talk *t);          /* What is left after an agreement */
  uint32_t most;                    /* People at once */
  const char *otherwise;            /* Told to who wants something else */
} part;

static const part PARTS[] = {
  { WAY_GIVE, WAY_TAKE, give, watch_taker, DROP_MOST_GUESTS, "They have something to give and take nothing here." },
  { WAY_TAKE, WAY_GIVE, take, report, DROP_MOST_GUESTS, "They wait to be given something." },
  { WAY_MEET, WAY_MEET, dwell, NULL, CIRCLE_MOST_DEVICES - 1u, "This is a circle of devices. Join it to send." }
};

static const part *part_of(const sdk_drop *d) {
  size_t i = 0u;

  while (i + 1u < sizeof(PARTS) / sizeof(PARTS[0]) && PARTS[i].way != d->way) {
    ++i;
  }

  return &PARTS[i];
}

static talk_end converse(talk *t, talk_end greeted) {
  const part *ours = part_of(t->drop);
  talk_end end = greeted == TALK_PASSED ? ours->act(t) : greeted;

  if (end == TALK_REFUSED && t->gives) {
    pudn_buf b = { NULL, 0u, 0u, 0 };

    pudn_buf_text(&b, "{\"say\":\"refused\",\"why\":");
    pudn_buf_json(&b, t->reason);
    pudn_buf_text(&b, "}");
    (void)say(t, &b);
  }

  conclude(t, end);

  if (end == TALK_PASSED && ours->follow != NULL) {
    ours->follow(t);
  }

  return end;
}

/* Told apart from a refusal, because trying again helps */
static const char BUSY[] = "busy";

/* Those who stay in a circle do not take the room of those who send */
static uint32_t *seats(sdk_drops *all, const sdk_drop *d) {
  return d->circle != NULL ? &all->stays : &all->talks;
}

/* A limited drop is not promised to more guests than it has uses */
static const char *admit(talk *t, const char *root_hex, const char *way) {
  sdk_drops *all = t->session->drops;
  sdk_drop *d = drop_at_place(all, root_hex);
  uint32_t busy = 0u;

  for (const sdk_guest *g = d != NULL ? d->guests : NULL; g != NULL; g = g->next) {
    busy += g->state < GUEST_MOVING;
  }

  if (d == NULL || (d->expires != 0u && drop_wall_ms() >= d->expires)) {
    return "Nobody waits here any more.";
  }

  const part *ours = part_of(d);

  if (way == NULL || strcmp(way, drop_way_name(ours->other)) != 0) {
    return ours->otherwise;
  }

  if (busy >= ours->most || (d->uses != DROP_FOREVER && busy >= d->uses) || *seats(all, d) >= DROP_MOST_TALKS) {
    return BUSY;
  }

  t->guest = drop_guest(d);

  if (t->guest == NULL) {
    return BUSY;
  }

  t->drop = d;
  t->gives = d->way == WAY_GIVE;
  d->refs++;
  ++*seats(all, d);

  return NULL;
}

static void leave(talk *t) {
  pthread_mutex_lock(&t->session->drops->lock);
  --*seats(t->session->drops, t->drop);
  pthread_mutex_unlock(&t->session->drops->lock);
}

/*
 * NAME
 *      sdk_talk_host - answer somebody who came to one of our places
 *
 * DESCRIPTION
 *      hello is the payload of their first frame. The line proves which place
 *      they know, so a caller that knows only an object finds nobody here.
 */
void sdk_talk_host(pudn_session *s, pudn_secure_conn *conn, int relayed, sdk_pass pass, const char *hello, size_t len) {
  talk t = { .session = s, .conn = conn, .pass = pass, .hosts = 1, .relayed = relayed };
  message m = { NULL, NULL, NULL, NULL };
  pudn_buf text = { NULL, 0u, 0u, 0 };

  if (len < 2u || hello[0] != 0) {
    return;
  }

  pudn_buf_put(&text, hello + 1, len - 1u);

  if (!read_message(&m, &text)) {
    return;
  }

  pthread_mutex_lock(&s->drops->lock);

  const char *why = strcmp(m.says, "hello") == 0 ? admit(&t, conn->root_hex, pudn_json_str(m.doc, m.root, "way")) : "";

  pthread_mutex_unlock(&s->drops->lock);

  if (why != NULL) {
    pudn_buf b = { NULL, 0u, 0u, 0 };

    pudn_buf_printf(&b, "{\"say\":\"%s\",\"why\":", why == BUSY ? BUSY : "refused");
    pudn_buf_json(&b, why);
    pudn_buf_text(&b, "}");
    (void)say(&t, &b);
    message_free(&m);

    return;
  }

  talk_end greeted = greet_caller(&t, &m);

  message_free(&m);
  (void)converse(&t, greeted);
  leave(&t);
  drop_release(t.drop);
}

/* Speak with the host of the place this drop calls at. The caller of this holds the drop. */
talk_end sdk_talk_call(sdk_drop *d, pudn_secure_conn *conn, int relayed) {
  talk t = { .session = d->session, .drop = d, .conn = conn, .relayed = relayed, .gives = d->way == WAY_GIVE };
  sdk_drops *all = d->session->drops;

  /* Without a relay of our own we are reached where we met */
  pthread_mutex_lock(&d->place->lock);

  for (uint32_t i = 0u; i < d->place->peer_count && t.lent.relay_count < PUDN_URI_MAX_RELAYS; ++i) {
    if (d->place->peers[i].kind == PEER_RELAY && drop_copy_way(t.lent.relays[t.lent.relay_count], d->place->peers[i].address)) {
      t.lent_told |= d->place->peers[i].told ? 1u << t.lent.relay_count : 0u;
      t.lent.relay_count++;
    }
  }

  pthread_mutex_unlock(&d->place->lock);
  pthread_mutex_lock(&all->lock);
  t.guest = drop_is_live(d) ? drop_guest(d) : NULL;
  *seats(all, d) += t.guest != NULL;
  pthread_mutex_unlock(&all->lock);

  if (t.guest == NULL) {
    return TALK_BROKEN;
  }

  talk_end end = converse(&t, greet_host(&t));

  if (d->follow[0] != '\0') {
    (void)drop_follow(d);
  }

  leave(&t);

  return end;
}
