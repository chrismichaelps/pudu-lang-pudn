/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The lists of drops and contacts: made on request, kept on disk, told as JSON.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "asked.h"
#include "drop.h"

#define DROP_FILE "drop.json"
#define DROP_FILE_BYTES (8u * 1024u * 1024u)
#define DROP_MOST_ENDED 64u /* Kept to look at */
#define HOUR_MS (60u * 60u * 1000u)
#define LONGEST_S (366u * 24u * 60u * 60u)
#define SEND_LIFETIME_S (7u * 24u * 60u * 60u) /* How long a contact may be away */

static const label WAYS[] = { { WAY_GIVE, "give" }, { WAY_TAKE, "take" }, { WAY_MEET, "meet" } };
static const label DROP_STATES[] = {
  { DROP_WAITING, "waiting" }, { DROP_CALLING, "calling" }, { DROP_DONE, "done" }, { DROP_DECLINED, "declined" },
  { DROP_FAILED, "failed" }, { DROP_EXPIRED, "expired" }, { DROP_CLOSED, "closed" }
};
static const label GUEST_STATES[] = {
  { GUEST_GREETING, "greeting" }, { GUEST_ASKING, "asking" }, { GUEST_WAITING, "waiting" }, { GUEST_MOVING, "moving" },
  { GUEST_PASSED, "passed" }, { GUEST_DELIVERED, "delivered" }, { GUEST_DECLINED, "declined" }, { GUEST_FAILED, "failed" }
};

const char *drop_way_name(drop_way way) { return NAME_OF(WAYS, way); }

static int way_of(const char *name, drop_way *out) {
  for (size_t i = 0u; name != NULL && i < sizeof(WAYS) / sizeof(WAYS[0]); ++i) {
    if (strcmp(WAYS[i].name, name) == 0) {
      *out = (drop_way)WAYS[i].value;

      return 1;
    }
  }

  return 0;
}

uint64_t drop_wall_ms(void) {
  struct timespec ts;

  (void)clock_gettime(CLOCK_REALTIME, &ts);

  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void free_guest(sdk_guest *g) {
  free(g->folder);
  free(g->note);
  free(g->items);
  free(g);
}

void drop_release(sdk_drop *d) {
  sdk_drops *all = d->session->drops;

  pthread_mutex_lock(&all->lock);

  int last = --d->refs == 0u;

  pthread_mutex_unlock(&all->lock);

  if (!last) {
    return;
  }

  while (d->guests != NULL) {
    sdk_guest *g = d->guests;

    d->guests = g->next;
    free_guest(g);
  }

  if (d->place != NULL) {
    sdk_place_close(d->place);
    sdk_object_release(d->place);
  }

  if (d->inbox != NULL) {
    drop_release(d->inbox);
  }

  free(d->circle);
  free(d->objects);
  free(d->note);
  free(d->folder);
  free(d);
}

int drop_is_live(const sdk_drop *d) {
  return d->state == DROP_WAITING || d->state == DROP_CALLING;
}

static int guest_is_live(const sdk_guest *g) {
  return g->state <= GUEST_MOVING;
}

sdk_drop *drop_at_place(sdk_drops *all, const char *root_hex) {
  for (sdk_drop *d = all->list; d != NULL; d = d->next) {
    if (d->hosts && drop_is_live(d) && strcmp(d->place->link.root_hex, root_hex) == 0) {
      return d;
    }
  }

  return NULL;
}

sdk_contact *drop_contact(sdk_drops *all, const char *id) {
  sdk_contact *c = all->contacts;

  while (c != NULL && strcmp(c->id, id) != 0) {
    c = c->next;
  }

  return c;
}

/* A new guest first in the list; the oldest of too many goes when its talk is over */
sdk_guest *drop_guest(sdk_drop *d) {
  sdk_guest *g = (sdk_guest *)calloc(1u, sizeof(*g));

  if (g == NULL || sdk_random_hex(g->id, PUDN_SDK_ID_BYTES - 1u) != PUDN_SDK_OK) {
    free(g);

    return NULL;
  }

  uint32_t count = 0u;
  sdk_guest **oldest = NULL;

  for (sdk_guest **p = &d->guests; *p != NULL; p = &(*p)->next) {
    ++count;
    oldest = guest_is_live(*p) ? oldest : p;
  }

  if (count >= DROP_MOST_GUESTS && oldest != NULL) {
    sdk_guest *gone = *oldest;

    *oldest = gone->next;
    free_guest(gone);
  }

  g->next = d->guests;
  d->guests = g;

  return g;
}

void drop_end(sdk_drop *d, drop_state state, const char *error) {
  if (!drop_is_live(d)) {
    return;
  }

  d->state = state;
  snprintf(d->error, sizeof(d->error), "%s", error != NULL ? error : "");
  sdk_place_close(d->place);
  d->session->drops->dirty = 1;

  if (d->inbox != NULL) {
    drop_end(d->inbox, state, NULL); /* However a circle ends, nobody calls its devices any more */
  }
}

/* Each of two contacts waits at one place and calls at the other */
static void standing_root(const sdk_contact *c, int ours, char root_hex[65]) {
  char text[128];
  int len = snprintf(text, sizeof(text), "PUDN-DROP-STAND-V1|%s|%s", c->hosted == ours ? "host" : "guest", c->pair);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, root_hex);
}

static sdk_drop *new_drop(pudn_session *s, int hosts, drop_way way) {
  sdk_drop *d = (sdk_drop *)calloc(1u, sizeof(*d));
  sdk_circle *circle = d != NULL && way == WAY_MEET ? (sdk_circle *)calloc(1u, sizeof(*circle)) : NULL;

  if (d == NULL || (circle == NULL && way == WAY_MEET) || sdk_random_hex(d->id, PUDN_SDK_ID_BYTES - 1u) != PUDN_SDK_OK) {
    free(circle);
    free(d);

    return NULL;
  }

  d->session = s;
  d->refs = 1u;
  d->hosts = hosts;
  d->way = way;
  d->state = hosts ? DROP_WAITING : DROP_CALLING;
  d->uses = 1u;
  d->circle = circle;

  return d;
}

/* Takes the drop over. The list keeps it alive from here on. */
static int32_t enlist(sdk_drop *d, const char *root_hex) {
  sdk_drops *all = d->session->drops;
  uint32_t live = 0u;

  d->place = sdk_place_open(d->session, root_hex, d->hosts ? PLACE_OURS : PLACE_THEIRS);

  if (d->place == NULL) {
    drop_release(d);

    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_lock(&all->lock);

  for (const sdk_drop *o = all->list; o != NULL; o = o->next) {
    live += drop_is_live(o) && (d->contact[0] == '\0' || !d->hosts);
  }

  int room = live < DROP_MOST_LIVE;

  if (room) {
    d->next = all->list;
    all->list = d;
    all->dirty = 1;
  }

  pthread_mutex_unlock(&all->lock);

  if (!room) {
    drop_release(d);
  }

  return room ? PUDN_SDK_OK : PUDN_SDK_ERR_LIMIT;
}

/* Our standing place for a contact, open as long as we know each other */
static int32_t open_standing(pudn_session *s, const sdk_contact *c) {
  char root[65];
  sdk_drop *d = new_drop(s, 1, WAY_TAKE);

  if (d == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  memcpy(d->contact, c->id, sizeof(d->contact));
  d->uses = DROP_FOREVER;
  standing_root(c, 1, root);
  d->place = sdk_place_open(s, root, PLACE_OURS);

  if (d->place == NULL) {
    free(d);

    return PUDN_SDK_ERR_OOM;
  }

  for (uint32_t i = 0u; i < c->lent_count; ++i) {
    sdk_object_lend(d->place, c->lent[i], (int)(c->lent_told >> i & 1u));
  }

  d->next = s->drops->list;
  s->drops->list = d;

  return PUDN_SDK_OK;
}

static uint32_t copy_relays(char out[PUDN_URI_MAX_RELAYS][PUDN_NET_ENDPOINT_BYTES], const pudn_parsed_uri *from) {
  memcpy(out, from->relays, sizeof(from->relays));

  return from->relay_count;
}

int drop_remember(sdk_drop *d, sdk_guest *g, const char pair[65], const pudn_parsed_uri *theirs, const pudn_parsed_uri *lent, uint32_t lent_told) {
  sdk_drops *all = d->session->drops;
  uint32_t count = 0u;

  for (const sdk_contact *c = all->contacts; c != NULL; c = c->next) {
    ++count;
  }

  sdk_contact *c = count < DROP_MOST_CONTACTS ? (sdk_contact *)calloc(1u, sizeof(*c)) : NULL;

  if (c == NULL || sdk_random_hex(c->id, PUDN_SDK_ID_BYTES - 1u) != PUDN_SDK_OK) {
    free(c);

    return 0;
  }

  memcpy(c->name, g->name, sizeof(c->name));
  memcpy(c->pair, pair, sizeof(c->pair));
  c->hosted = d->hosts;
  c->relay_count = copy_relays(c->relays, theirs);
  c->lent_count = copy_relays(c->lent, lent);
  c->lent_told = lent_told;

  if (open_standing(d->session, c) != PUDN_SDK_OK) {
    free(c);

    return 0;
  }

  c->next = all->contacts;
  all->contacts = c;
  memcpy(g->contact, c->id, sizeof(g->contact));
  all->dirty = 1;

  return 1;
}

/* JSON told to the person here */

static void put_guest(pudn_buf *b, const sdk_guest *g) {
  pudn_buf_printf(b, "{\"id\":\"%s\",\"state\":\"%s\"", g->id, NAME_OF(GUEST_STATES, g->state));
  put_text(b, "check", g->check);
  put_text(b, "name", g->name);
  put_text(b, "contact", g->contact);
  put_text(b, "note", g->note);
  put_u64(b, "movedBytes", g->moved);
  put_text(b, "error", g->error);
  pudn_buf_text(b, ",\"items\":[");

  for (uint32_t i = 0u; i < g->item_count; ++i) {
    pudn_buf_text(b, i > 0u ? ",{\"name\":" : "{\"name\":");
    pudn_buf_json(b, g->items[i].name);
    put_u64(b, "bytes", g->items[i].bytes);
    put_u64(b, "files", g->items[i].files);
    put_text(b, "object", g->items[i].object);
    pudn_buf_text(b, "}");
  }

  pudn_buf_text(b, "]}");
}

/* What the person asked for, the same on disk and on a screen */
static void put_request(pudn_buf *b, const sdk_drop *d) {
  put_text(b, "contact", d->contact);
  put_text(b, "note", d->note);
  put_text(b, "downloadDir", d->folder);
  put_u64(b, "uses", d->uses == DROP_FOREVER ? 0u : d->uses);
  put_u64(b, "expires", d->expires);
  put_flag(b, "takeAll", d->take_all);
  put_u64(b, "mostBytes", d->most_bytes);
  put_flag(b, "confirm", d->confirm);
  put_flag(b, "remember", d->remember);
  pudn_buf_text(b, ",\"objects\":[");

  for (uint32_t i = 0u; i < d->object_count; ++i) {
    pudn_buf_printf(b, "%s\"%s\"", i > 0u ? "," : "", d->objects[i]);
  }

  pudn_buf_text(b, "]");
}

int drop_copy_way(char out[PUDN_NET_ENDPOINT_BYTES], const char *address) {
  size_t len = strlen(address);

  if (len >= PUDN_NET_ENDPOINT_BYTES) {
    return 0;
  }

  memcpy(out, address, len + 1u);

  return 1;
}

/* The ways we know to a place of somebody else */
static void known_ways(sdk_object *place, pudn_parsed_uri *out) {
  pthread_mutex_lock(&place->lock);

  for (uint32_t i = 0u; i < place->peer_count; ++i) {
    const sdk_peer *p = &place->peers[i];

    if (p->kind == PEER_DIRECT && out->peer_count < PUDN_URI_MAX_PEERS) {
      out->peer_count += (uint32_t)drop_copy_way(out->peers[out->peer_count], p->address);
    } else if (p->kind == PEER_RELAY && out->relay_count < PUDN_URI_MAX_RELAYS) {
      out->relay_count += (uint32_t)drop_copy_way(out->relays[out->relay_count], p->address);
    }
  }

  pthread_mutex_unlock(&place->lock);
}

int drop_self(const sdk_drop *circle, sdk_device *out) {
  const sdk_drops *all = circle->session->drops;
  sdk_invite address;

  memset(&address, 0, sizeof(address));
  memcpy(address.code, circle->inbox->code, sizeof(address.code));
  sdk_object_ways(circle->inbox->place, &address.hints);

  return circle_make(all->name, all->kind, &address, out);
}

static void put_devices(pudn_buf *b, const sdk_drop *d) {
  const sdk_circle *c = d->circle;
  sdk_device self;
  char mark[CIRCLE_MARK_BYTES];

  if (c == NULL || d->inbox == NULL) {
    return;
  }

  memset(&self, 0, sizeof(self));
  circle_id(d->inbox->code, self.id);
  sdk_text_clean(self.name, sizeof(self.name), d->session->drops->name, 0);
  circle_mark(c, &self, &self, mark);
  put_text(b, "self", self.id);
  put_text(b, "selfMark", mark);
  put_flag(b, "here", d->hosts || c->here);
  pudn_buf_printf(b, ",\"unreachable\":%u,\"devices\":", (unsigned)c->unreachable);
  circle_show(b, c, &self);
}

static void put_drop(pudn_buf *b, const sdk_drop *d) {
  pudn_buf_printf(b, "{\"id\":\"%s\",\"hosts\":%s,\"way\":\"%s\",\"state\":\"%s\"", d->id, d->hosts ? "true" : "false",
                  NAME_OF(WAYS, d->way), NAME_OF(DROP_STATES, d->state));
  put_text(b, "circle", d->inside);
  put_text(b, "device", d->device);

  if (d->code[0] != '\0' && d->inside[0] == '\0' && d->device[0] == '\0') {
    char shown[SDK_CODE_BYTES + 8u];
    pudn_parsed_uri hints;
    pudn_buf link = { NULL, 0u, 0u, 0 };

    sdk_invite_show(d->code, shown);
    put_text(b, "code", shown);

    if (d->hosts || d->circle != NULL) {
      memset(&hints, 0, sizeof(hints));
      (d->hosts ? sdk_object_ways : known_ways)(d->place, &hints);
      memcpy(hints.name, d->session->drops->name, DROP_NAME_BYTES);
      (void)sdk_invite_link(d->code, &hints, &link);

      if (d->circle != NULL && link.data != NULL) {
        pudn_buf_text(&link, strchr(link.data, '?') != NULL ? "&circle=1" : "?circle=1");
      }

      put_text(b, "link", link.data);
      pudn_buf_free(&link);
    }
  }

  put_request(b, d);
  put_text(b, "error", d->error);
  put_devices(b, d);
  pudn_buf_text(b, ",\"guests\":[");

  for (const sdk_guest *g = d->circle == NULL ? d->guests : NULL; g != NULL; g = g->next) {
    put_guest(b, g);
    pudn_buf_text(b, g->next != NULL ? "," : "");
  }

  pudn_buf_text(b, "]}");
}

/* A standing place or an inbox shows only once somebody came */
static int is_shown(const sdk_drop *d) {
  return !d->hosts || (d->contact[0] == '\0' && d->inside[0] == '\0') || d->guests != NULL;
}

int32_t pudn_session_drops_json(pudn_session *s, char **out) {
  sdk_drops *all = s->drops;
  pudn_buf b = { NULL, 0u, 0u, 0 };
  const char *sep = "";

  pthread_mutex_lock(&all->lock);
  pudn_buf_text(&b, "{\"name\":");
  pudn_buf_json(&b, all->name);
  put_text(&b, "device", all->kind);
  pudn_buf_text(&b, ",\"drops\":[");

  for (const sdk_drop *d = all->list; d != NULL; d = d->next) {
    if (is_shown(d)) {
      pudn_buf_text(&b, sep);
      put_drop(&b, d);
      sep = ",";
    }
  }

  pudn_buf_text(&b, "],\"contacts\":[");

  for (const sdk_contact *c = all->contacts; c != NULL; c = c->next) {
    pudn_buf_printf(&b, "{\"id\":\"%s\"", c->id);
    put_text(&b, "name", c->name);
    put_flag(&b, "trusted", c->trusted);
    pudn_buf_text(&b, c->next != NULL ? "}," : "}");
  }

  pudn_buf_text(&b, "]}");
  pthread_mutex_unlock(&all->lock);

  return take_text(&b, out);
}

/* On disk */

static void put_ways(pudn_buf *b, const sdk_drop *d) {
  char ways[SDK_MAX_PEERS][PUDN_NET_ENDPOINT_BYTES];
  static const struct { const char *key; peer_kind kind; } KINDS[] = { { "peers", PEER_DIRECT }, { "relays", PEER_RELAY } };

  for (size_t k = 0u; k < sizeof(KINDS) / sizeof(KINDS[0]); ++k) {
    uint32_t count = 0u;

    pthread_mutex_lock(&d->place->lock);

    for (uint32_t i = 0u; i < d->place->peer_count && count < PUDN_URI_MAX_RELAYS; ++i) {
      if (d->place->peers[i].kind == KINDS[k].kind) {
        count += (uint32_t)drop_copy_way(ways[count], d->place->peers[i].address);
      }
    }

    pthread_mutex_unlock(&d->place->lock);
    put_list(b, KINDS[k].key, ways, count);
  }
}

static void save(pudn_session *s) {
  sdk_drops *all = s->drops;
  pudn_buf b = { NULL, 0u, 0u, 0 };
  const char *sep = "";

  pthread_mutex_lock(&all->save_lock);
  pthread_mutex_lock(&all->lock);

  int due = all->dirty;

  all->dirty = 0;
  pudn_buf_text(&b, due ? "{\"version\":1,\"name\":" : "");

  if (due) {
    pudn_buf_json(&b, all->name);
    put_text(&b, "device", all->kind);
    pudn_buf_text(&b, ",\"contacts\":[");
  }

  for (const sdk_contact *c = all->contacts; due && c != NULL; c = c->next) {
    pudn_buf_printf(&b, "{\"id\":\"%s\",\"pair\":\"%s\"", c->id, c->pair);
    put_text(&b, "name", c->name);
    put_flag(&b, "hosted", c->hosted);
    put_flag(&b, "trusted", c->trusted);
    put_list(&b, "relays", c->relays, c->relay_count);
    put_list(&b, "lent", c->lent, c->lent_count);
    pudn_buf_printf(&b, ",\"lentTold\":%u", c->lent_told);
    pudn_buf_text(&b, c->next != NULL ? "}," : "}");
  }

  pudn_buf_text(&b, due ? "],\"drops\":[" : "");

  for (const sdk_drop *d = all->list; due && d != NULL; d = d->next) {
    if (drop_is_live(d) && (!d->hosts || (d->contact[0] == '\0' && d->inside[0] == '\0'))) {
      pudn_buf_printf(&b, "%s{\"hosts\":%s,\"way\":\"%s\"", sep, d->hosts ? "true" : "false", NAME_OF(WAYS, d->way));
      put_text(&b, "code", d->code);
      put_text(&b, "device", d->device);
      put_text(&b, "root", d->place->link.root_hex); /* Finding it again takes as long as the first time */
      put_request(&b, d);
      put_ways(&b, d);
      pudn_buf_text(&b, "}");
      sep = ",";
    }
  }

  pudn_buf_text(&b, due ? "]}" : "");
  pthread_mutex_unlock(&all->lock);

  if (due) {
    char *path = sdk_join(s->state_dir, DROP_FILE);

    if (path == NULL || b.failed || pudn_write_file_atomic(path, b.data, b.len, 0600u) != PUDN_PLAYER_OK) {
      pthread_mutex_lock(&all->lock);
      all->dirty = 1;
      pthread_mutex_unlock(&all->lock);
    }

    free(path);
  }

  pthread_mutex_unlock(&all->save_lock);
  pudn_buf_free(&b);
}

/* Requests */

static int32_t keep_object(sdk_drop *d, const char *id) {
  sdk_object *o = d->object_count < DROP_MOST_ITEMS ? sdk_object_find(d->session, id) : NULL;

  if (o == NULL) {
    return d->object_count < DROP_MOST_ITEMS ? PUDN_SDK_ERR_NOT_FOUND : PUDN_SDK_ERR_LIMIT;
  }

  for (uint32_t i = 0u; i < d->object_count; ++i) {
    if (strcmp(d->objects[i], o->id) == 0) {
      sdk_object_release(o);

      return PUDN_SDK_OK;
    }
  }

  void *grown = realloc(d->objects, (d->object_count + 1u) * sizeof(d->objects[0]));

  if (grown != NULL) {
    d->objects = (char (*)[PUDN_SDK_ID_BYTES])grown;
    memcpy(d->objects[d->object_count++], o->id, PUDN_SDK_ID_BYTES);
  }

  sdk_object_release(o);

  return grown != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_OOM;
}

/* What is given: objects of this session, files that become objects now, or only a note */
static int32_t read_gifts(const asked *a, sdk_drop *d) {
  const char *note = text_in(a, "note");
  int32_t rc = note == NULL || strlen(note) < DROP_NOTE_BYTES ? copy_optional(&d->note, note) : PUDN_SDK_ERR_LIMIT;

  for (const pudn_json_node *n = list_in(a, "objects"); rc == PUDN_SDK_OK && n != NULL; n = pudn_json_next(a->doc, n)) {
    rc = n->kind == PUDN_JSON_STRING ? keep_object(d, n->text) : PUDN_SDK_ERR_ARG;
  }

  const pudn_add_options options = { NULL, 0u, 0, NULL, 0, sdk_location_asked(a->doc, a->root) };

  for (const pudn_json_node *n = list_in(a, "paths"); rc == PUDN_SDK_OK && n != NULL; n = pudn_json_next(a->doc, n)) {
    char id[PUDN_SDK_ID_BYTES];

    rc = n->kind == PUDN_JSON_STRING ? pudn_session_add_path(a->session, n->text, &options, id) : PUDN_SDK_ERR_ARG;
    rc = rc == PUDN_SDK_OK ? keep_object(d, id) : rc;
  }

  return rc;
}

static int brings(const asked *a) {
  return list_in(a, "objects") != NULL || list_in(a, "paths") != NULL || text_in(a, "note") != NULL;
}

static int32_t read_drop(const asked *a, int hosts, drop_way way, uint64_t lifetime_s, sdk_drop **out) {
  sdk_drop *d = new_drop(a->session, hosts, way);

  if (d == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  const char *folder = text_in(a, "downloadDir");
  uint64_t uses = number_in(a, "uses", 1u);
  uint64_t lifetime = number_in(a, "lifetime", lifetime_s);
  uint64_t most = 0u;
  int32_t rc = folder == NULL || folder[0] == '\0' || folder[0] == '/' ? copy_optional(&d->folder, folder) : PUDN_SDK_ERR_ARG;

  /* A limit that cannot be read must not become no limit */
  if (pudn_json_get(a->doc, a->root, "mostBytes") != NULL && pudn_json_u64(a->doc, a->root, "mostBytes", &most) != PUDN_PLAYER_OK) {
    rc = PUDN_SDK_ERR_ARG;
  }

  rc = rc == PUDN_SDK_OK ? read_gifts(a, d) : rc;

  if (rc == PUDN_SDK_OK && (lifetime > LONGEST_S || (way == WAY_GIVE) != (d->object_count > 0u || d->note != NULL))) {
    rc = PUDN_SDK_ERR_ARG;
  }

  if (rc != PUDN_SDK_OK) {
    drop_release(d);

    return rc;
  }

  d->uses = uses == 0u || uses >= DROP_FOREVER ? DROP_FOREVER : (uint32_t)uses;
  d->expires = lifetime == 0u ? 0u : drop_wall_ms() + lifetime * 1000u;
  d->take_all = flag_in(a, "takeAll");
  d->most_bytes = most;
  d->confirm = flag_in(a, "confirm");
  d->remember = flag_in(a, "remember");
  *out = d;

  return PUDN_SDK_OK;
}

static int32_t tell_drop(sdk_drop *d, char **out) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  pthread_mutex_lock(&d->session->drops->lock);
  put_drop(&b, d);
  pthread_mutex_unlock(&d->session->drops->lock);

  return take_text(&b, out);
}

/* Whether others said where it is, and not the person here */
static int was_told(const sdk_drop *d) { return d->contact[0] != '\0' || d->device[0] != '\0'; }

/* Enlist while holding on to it, so that it can still be told */
static int32_t enlist_and_tell(sdk_drop *d, const char *root, const pudn_parsed_uri *hints, char **out) {
  d->refs++;

  int32_t rc = enlist(d, root);

  if (rc == PUDN_SDK_OK && hints != NULL) {
    sdk_finder_meet(d->session, hints, was_told(d));
    (was_told(d) ? sdk_object_add_told : sdk_object_add_hints)(d->place, hints);
  }

  rc = rc == PUDN_SDK_OK ? tell_drop(d, out) : rc;
  drop_release(d);

  return rc;
}

/* Put the drop at another place. The caller holds the lock of the drops. */
static int32_t move_place(sdk_drop *d, sdk_object *next) {
  sdk_object *was = d->place;

  if (next == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  d->place = next;
  sdk_place_close(was);
  sdk_object_release(was);

  return PUDN_SDK_OK;
}

/* A member takes the link the keeper sent and calls at the new place */
int drop_follow(sdk_drop *d) {
  sdk_invite invite;
  char root[65];
  char link[CIRCLE_ADDRESS_BYTES];
  sdk_object *next;
  int32_t rc;

  pthread_mutex_lock(&d->session->drops->lock);
  snprintf(link, sizeof(link), "%s", d->follow);
  d->follow[0] = '\0';
  pthread_mutex_unlock(&d->session->drops->lock);

  if (link[0] == '\0' || d->hosts || d->circle == NULL || sdk_invite_read(link, &invite) != PUDN_SDK_OK ||
      sdk_invite_root(invite.code, root) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_ARG;
  }

  next = sdk_place_open(d->session, root, PLACE_THEIRS);

  if (next == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  sdk_finder_meet(d->session, &invite.hints, 1);
  sdk_object_add_told(next, &invite.hints);
  pthread_mutex_lock(&d->session->drops->lock);
  rc = drop_is_live(d) ? move_place(d, next) : PUDN_SDK_ERR_ARG;
  memcpy(d->code, invite.code, sizeof(d->code));
  d->session->drops->dirty = 1;
  pthread_mutex_unlock(&d->session->drops->lock);

  if (rc != PUDN_SDK_OK) {
    sdk_place_close(next);
    sdk_object_release(next);
  }

  return rc;
}

/*
 * The keeper removes one device. The circle code changes, so the old link
 * admits nobody, and the members who stay are told the new link.
 */
static int32_t ask_remove(const asked *a, char **out) {
  const char *id = text_in(a, "drop");
  const char *device = text_in(a, "device");
  char code[SDK_CODE_BYTES];
  char root[65];
  char link[CIRCLE_ADDRESS_BYTES];
  pudn_parsed_uri hints;
  pudn_buf made = { NULL, 0u, 0u, 0 };
  sdk_drop *d = NULL;
  sdk_object *next = NULL;
  int32_t rc = PUDN_SDK_ERR_ARG;

  if (id == NULL || id[0] == '\0' || device == NULL || device[0] == '\0') {
    return PUDN_SDK_ERR_ARG;
  }

  rc = sdk_invite_make(1, code);
  rc = rc == PUDN_SDK_OK ? sdk_invite_root(code, root) : rc;

  if (rc != PUDN_SDK_OK) {
    return rc;
  }

  next = sdk_place_open(a->session, root, PLACE_OURS);

  if (next == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_lock(&a->session->drops->lock);

  for (sdk_drop *one = a->session->drops->list; one != NULL; one = one->next) {
    if (strcmp(one->id, id) == 0) {
      d = one;
    }
  }

  if (d == NULL || !d->hosts || d->circle == NULL || !drop_is_live(d) || circle_find(d->circle, device) == NULL) {
    pthread_mutex_unlock(&a->session->drops->lock);
    sdk_place_close(next);
    sdk_object_release(next);

    return d == NULL ? PUDN_SDK_ERR_NOT_FOUND : PUDN_SDK_ERR_ARG;
  }

  memset(&hints, 0, sizeof(hints));
  sdk_object_ways(d->place, &hints);
  memcpy(hints.name, a->session->drops->name, DROP_NAME_BYTES);
  rc = sdk_invite_link(code, &hints, &made);

  if (rc == PUDN_SDK_OK && made.data != NULL) {
    pudn_buf_text(&made, strchr(made.data, '?') != NULL ? "&circle=1" : "?circle=1");
  }

  if (rc != PUDN_SDK_OK || made.data == NULL || made.len >= sizeof(link)) {
    pthread_mutex_unlock(&a->session->drops->lock);
    free(made.data);
    sdk_place_close(next);
    sdk_object_release(next);

    return rc != PUDN_SDK_OK ? rc : PUDN_SDK_ERR_ARG;
  }

  snprintf(link, sizeof(link), "%s", made.data);
  free(made.data);
  rc = move_place(d, next);
  memcpy(d->code, code, sizeof(d->code));
  snprintf(d->again, sizeof(d->again), "%s", link);
  snprintf(d->gone, sizeof(d->gone), "%s", device);
  d->turn++;
  circle_remove(d->circle, device);
  a->session->drops->dirty = 1;
  pthread_mutex_unlock(&a->session->drops->lock);

  return tell_drop(d, out);
}

/* Take one off the list; its talks notice that it is closed */
static int32_t close_drop(pudn_session *s, int (*picks)(const sdk_drop *d, const char *id), const char *id) {
  sdk_drops *all = s->drops;
  int32_t rc = PUDN_SDK_ERR_NOT_FOUND;

  for (sdk_drop *gone = NULL;;) {
    pthread_mutex_lock(&all->lock);

    sdk_drop **p = &all->list;

    while (*p != NULL && !picks(*p, id)) {
      p = &(*p)->next;
    }

    gone = *p;

    if (gone != NULL) {
      *p = gone->next;
      drop_end(gone, DROP_CLOSED, NULL);
      gone->state = DROP_CLOSED;
      all->dirty = 1;
      rc = PUDN_SDK_OK;
    }

    pthread_mutex_unlock(&all->lock);

    if (gone == NULL) {
      return rc;
    }

    drop_release(gone);
  }
}

/* Every visit to a circle has an address of its own, which ends with the visit */
static int32_t open_inbox(sdk_drop *circle, const pudn_parsed_uri *hints) {
  char root[65];
  sdk_drop *d = new_drop(circle->session, 1, WAY_TAKE);
  int32_t rc = d != NULL ? copy_optional(&d->folder, circle->folder) : PUDN_SDK_ERR_OOM;

  rc = rc == PUDN_SDK_OK ? sdk_invite_make(1, d->code) : rc;
  rc = rc == PUDN_SDK_OK ? sdk_invite_root(d->code, root) : rc;

  if (rc != PUDN_SDK_OK) {
    if (d != NULL) {
      drop_release(d);
    }

    return rc;
  }

  d->uses = DROP_FOREVER;
  d->take_all = circle->take_all;
  d->most_bytes = circle->most_bytes;
  memcpy(d->inside, circle->id, sizeof(d->inside));
  d->refs++;
  rc = enlist(d, root);

  if (rc != PUDN_SDK_OK) {
    drop_release(d);

    return rc;
  }

  /* Without a relay of our own we are reached where the circle meets */
  for (uint32_t i = 0u; hints != NULL && i < hints->relay_count; ++i) {
    sdk_object_lend(d->place, hints->relays[i], 0);
  }

  circle->inbox = d;

  return PUDN_SDK_OK;
}

static int is_inbox(const sdk_drop *d, const char *id) { return strcmp(d->inside, id) == 0; }

static int32_t enlist_circle(sdk_drop *d, const char *root, const pudn_parsed_uri *hints, char **out) {
  char id[PUDN_SDK_ID_BYTES];
  pudn_session *s = d->session;

  memcpy(id, d->id, sizeof(id));
  d->uses = DROP_FOREVER;

  int32_t rc = open_inbox(d, hints);

  if (rc != PUDN_SDK_OK) {
    drop_release(d);

    return rc;
  }

  rc = enlist_and_tell(d, root, hints, out);

  if (rc != PUDN_SDK_OK) {
    (void)close_drop(s, is_inbox, id);
  }

  return rc;
}

static int32_t ask_open(const asked *a, char **out) {
  const char *way = text_in(a, "way");
  char root[65];
  sdk_drop *d = NULL;
  drop_way kind = brings(a) ? WAY_GIVE : WAY_TAKE;

  if (way != NULL && !way_of(way, &kind)) {
    return PUDN_SDK_ERR_ARG;
  }

  int32_t rc = read_drop(a, 1, kind, kind == WAY_MEET ? 0u : HOUR_MS / 1000u, &d);

  if (rc != PUDN_SDK_OK) {
    return rc;
  }

  /* A place that stays open gives a searcher more time, so its code is longer */
  int stays = kind == WAY_MEET || d->uses != 1u || d->expires == 0u || d->expires > drop_wall_ms() + HOUR_MS;

  rc = sdk_invite_make(stays, d->code);
  rc = rc == PUDN_SDK_OK ? sdk_invite_root(d->code, root) : rc;

  if (rc != PUDN_SDK_OK) {
    drop_release(d);

    return rc;
  }

  return kind == WAY_MEET ? enlist_circle(d, root, NULL, out) : enlist_and_tell(d, root, NULL, out);
}

/* The address of a device that is in a circle with this one */
static int32_t find_device(const asked *a, const char *id, sdk_invite *out) {
  sdk_drops *all = a->session->drops;
  int32_t rc = PUDN_SDK_ERR_NOT_FOUND;

  pthread_mutex_lock(&all->lock);

  for (const sdk_drop *d = all->list; d != NULL && rc != PUDN_SDK_OK; d = d->next) {
    const sdk_device *device = d->circle != NULL && drop_is_live(d) ? circle_find(d->circle, id) : NULL;

    rc = device != NULL ? sdk_invite_read(device->address, out) : rc;
  }

  pthread_mutex_unlock(&all->lock);

  return rc;
}

static int32_t ask_call(const asked *a, char **out) {
  const char *to = text_in(a, "to");
  const char *device = text_in(a, "device");
  const char *way = text_in(a, "way");
  char root[65];
  sdk_invite invite;
  sdk_drop *d = NULL;
  drop_way kind = brings(a) ? WAY_GIVE : WAY_TAKE;

  if ((to == NULL) == (device == NULL) || (way != NULL && !way_of(way, &kind))) {
    return PUDN_SDK_ERR_ARG;
  }

  int32_t rc = device != NULL ? find_device(a, device, &invite) : sdk_invite_read(to, &invite);

  if (rc != PUDN_SDK_OK || (device != NULL && kind != WAY_GIVE)) {
    return rc != PUDN_SDK_OK ? rc : PUDN_SDK_ERR_ARG;
  }

  kind = invite.circle && device == NULL ? WAY_MEET : kind;
  rc = read_drop(a, 0, kind, kind == WAY_MEET ? 0u : HOUR_MS / 1000u, &d);
  rc = rc == PUDN_SDK_OK ? sdk_invite_root(invite.code, root) : rc;

  if (rc != PUDN_SDK_OK) {
    if (d != NULL) {
      drop_release(d);
    }

    return rc;
  }

  memcpy(d->code, invite.code, sizeof(d->code));
  snprintf(d->device, sizeof(d->device), "%s", device != NULL ? device : "");
  d->uses = 1u;

  return kind == WAY_MEET ? enlist_circle(d, root, &invite.hints, out) : enlist_and_tell(d, root, &invite.hints, out);
}

/* One call for every contact, so that each may be answered when that person is there */
static int32_t ask_send(const asked *a, char **out) {
  pudn_buf b = { NULL, 0u, 0u, 0 };
  uint32_t sent = 0u;
  int32_t rc = PUDN_SDK_OK;

  pudn_buf_text(&b, "{\"drops\":[");

  for (const pudn_json_node *n = list_in(a, "contacts"); rc == PUDN_SDK_OK && n != NULL; n = pudn_json_next(a->doc, n)) {
    pudn_parsed_uri hints;
    sdk_drop *d = NULL;
    char root[65] = "";
    char *told = NULL;

    memset(&hints, 0, sizeof(hints));
    pthread_mutex_lock(&a->session->drops->lock);

    const sdk_contact *c = n->kind == PUDN_JSON_STRING ? drop_contact(a->session->drops, n->text) : NULL;

    if (c != NULL) {
      standing_root(c, 0, root);
      memcpy(hints.relays, c->relays, sizeof(hints.relays));
      hints.relay_count = c->relay_count;
    }

    pthread_mutex_unlock(&a->session->drops->lock);
    rc = c == NULL ? PUDN_SDK_ERR_NOT_FOUND : read_drop(a, 0, WAY_GIVE, SEND_LIFETIME_S, &d);

    if (rc == PUDN_SDK_OK) {
      snprintf(d->contact, sizeof(d->contact), "%s", n->text);
      d->uses = 1u;
      rc = enlist_and_tell(d, root, &hints, &told);
    }

    if (rc == PUDN_SDK_OK) {
      pudn_buf_text(&b, sent++ > 0u ? "," : "");
      pudn_buf_text(&b, told);
    }

    free(told);
  }

  pudn_buf_text(&b, "]}");

  if (rc != PUDN_SDK_OK || sent == 0u) {
    pudn_buf_free(&b);

    return rc != PUDN_SDK_OK ? rc : PUDN_SDK_ERR_ARG;
  }

  return take_text(&b, out);
}

static int32_t ask_answer(const asked *a, char **out) {
  const char *id = text_in(a, "guest");
  const char *folder = text_in(a, "downloadDir");
  const pudn_json_node *accept = pudn_json_get(a->doc, a->root, "accept");
  int32_t rc = PUDN_SDK_ERR_NOT_FOUND;

  if (id == NULL || accept == NULL || accept->kind != PUDN_JSON_BOOL || (folder != NULL && folder[0] != '/' && folder[0] != '\0')) {
    return PUDN_SDK_ERR_ARG;
  }

  pthread_mutex_lock(&a->session->drops->lock);

  for (sdk_drop *d = a->session->drops->list; d != NULL; d = d->next) {
    for (sdk_guest *g = d->guests; g != NULL; g = g->next) {
      if (strcmp(g->id, id) == 0 && g->state == GUEST_ASKING && g->answer == ANSWER_NONE) {
        free(g->folder);
        rc = copy_optional(&g->folder, folder);
        g->remember = flag_in(a, "remember");
        g->answer = rc == PUDN_SDK_OK && accept->boolean ? ANSWER_YES : ANSWER_NO;
      }
    }
  }

  pthread_mutex_unlock(&a->session->drops->lock);

  return tell_ok(rc, out);
}

/* A circle goes together with its inbox */
static int has_id(const sdk_drop *d, const char *id) {
  return is_inbox(d, id) || (strcmp(d->id, id) == 0 && (!d->hosts || (d->contact[0] == '\0' && d->inside[0] == '\0')));
}

static int is_for(const sdk_drop *d, const char *id) { return strcmp(d->contact, id) == 0; }

static int32_t ask_close(const asked *a, char **out) {
  const char *id = text_in(a, "drop");

  return id != NULL && id[0] != '\0' ? tell_ok(close_drop(a->session, has_id, id), out) : PUDN_SDK_ERR_ARG;
}

static int32_t ask_contact(const asked *a, char **out) {
  const char *id = text_in(a, "contact");
  const char *name = text_in(a, "name");

  pthread_mutex_lock(&a->session->drops->lock);

  sdk_contact *c = id != NULL ? drop_contact(a->session->drops, id) : NULL;

  if (c != NULL) {
    if (name != NULL) {
      sdk_text_clean(c->name, sizeof(c->name), name, 0);
    }

    c->trusted = pudn_json_bool(a->doc, a->root, "trusted", c->trusted);
    a->session->drops->dirty = 1;
  }

  pthread_mutex_unlock(&a->session->drops->lock);

  return tell_ok(c != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_NOT_FOUND, out);
}

static int32_t ask_forget(const asked *a, char **out) {
  sdk_drops *all = a->session->drops;
  const char *id = text_in(a, "contact");

  if (id == NULL || id[0] == '\0') {
    return PUDN_SDK_ERR_ARG;
  }

  pthread_mutex_lock(&all->lock);

  sdk_contact **p = &all->contacts;

  while (*p != NULL && strcmp((*p)->id, id) != 0) {
    p = &(*p)->next;
  }

  sdk_contact *gone = *p;

  if (gone != NULL) {
    *p = gone->next;
    all->dirty = 1;
  }

  pthread_mutex_unlock(&all->lock);

  if (gone == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  (void)close_drop(a->session, is_for, id);
  free(gone);

  return tell_ok(PUDN_SDK_OK, out);
}

static int32_t ask_name(const asked *a, char **out) {
  const char *name = text_in(a, "name");
  const char *kind = text_in(a, "device");

  if (name == NULL && kind == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  pthread_mutex_lock(&a->session->drops->lock);

  if (name != NULL) {
    sdk_text_clean(a->session->drops->name, DROP_NAME_BYTES, name, 0);
  }

  if (kind != NULL) {
    snprintf(a->session->drops->kind, CIRCLE_KIND_BYTES, "%s", circle_kind(kind));
  }

  a->session->drops->dirty = 1;
  pthread_mutex_unlock(&a->session->drops->lock);

  return tell_ok(PUDN_SDK_OK, out);
}

typedef struct {
  const char *name;
  int32_t (*run)(const asked *a, char **out);
} drop_action;

static const drop_action ACTIONS[] = {
  { "open", ask_open }, { "call", ask_call }, { "send", ask_send }, { "answer", ask_answer }, { "close", ask_close },
  { "remove", ask_remove }, { "contact", ask_contact }, { "forget", ask_forget }, { "name", ask_name }
};

/*
 * NAME
 *      pudn_session_drop - send to somebody, or receive from them
 *
 * SYNOPSIS
 *      int32_t pudn_session_drop(pudn_session *session, const char *action,
 *                                const char *request, char **out);
 *
 * DESCRIPTION
 *      The request is a JSON object, and so is the answer. open waits at a new
 *      place, or opens a circle of devices when the way is meet, call goes to
 *      the place of a code or link or to a device of a circle, send goes to contacts,
 *      answer decides about a guest, close ends a drop, contact changes and
 *      forget removes somebody, and name sets what others are told about us.
 */
int32_t pudn_session_drop(pudn_session *s, const char *action, const char *request, char **out) {
  int32_t rc = PUDN_SDK_ERR_ARG;

  if (s == NULL || action == NULL || request == NULL || out == NULL) {
    return rc;
  }

  *out = NULL;

  pudn_json_doc *doc = pudn_json_parse(request, strlen(request));
  asked a = { s, doc, doc != NULL ? pudn_json_root(doc) : NULL };

  for (size_t i = 0u; a.root != NULL && a.root->kind == PUDN_JSON_OBJECT && i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); ++i) {
    if (strcmp(ACTIONS[i].name, action) == 0) {
      rc = ACTIONS[i].run(&a, out);
      save(s);
      break;
    }
  }

  pudn_json_free(doc);

  return rc;
}

/* From the start of a session to its end */

static void restore_contact(pudn_session *s, const asked *a) {
  const char *id = text_in(a, "id");
  const char *pair = text_in(a, "pair");
  sdk_contact *c = (sdk_contact *)calloc(1u, sizeof(*c));

  if (c == NULL || id == NULL || strlen(id) != sizeof(c->id) - 1u || strspn(id, "0123456789abcdef") != sizeof(c->id) - 1u ||
      pair == NULL || !pudn_is_digest_hex(pair, strlen(pair))) {
    free(c);

    return;
  }

  memcpy(c->id, id, sizeof(c->id));
  memcpy(c->pair, pair, sizeof(c->pair));
  sdk_text_clean(c->name, sizeof(c->name), text_in(a, "name"), 0);
  c->hosted = flag_in(a, "hosted");
  c->trusted = flag_in(a, "trusted");
  c->relay_count = relays_in(a, "relays", c->relays);
  c->lent_count = relays_in(a, "lent", c->lent);
  c->lent_told = (uint32_t)number_in(a, "lentTold", 0u);

  if (open_standing(s, c) != PUDN_SDK_OK) {
    free(c);

    return;
  }

  c->next = s->drops->contacts;
  s->drops->contacts = c;
}

/* Objects that were removed in the meantime are left out, and with the last of them the drop */
static void restore_drop(pudn_session *s, const asked *a) {
  const char *way = text_in(a, "way");
  const char *code = text_in(a, "code");
  const char *contact = text_in(a, "contact");
  const char *kept = text_in(a, "root");
  drop_way kind = WAY_TAKE;
  char root[65];
  pudn_parsed_uri hints;
  sdk_invite invite;
  uint64_t expires = number_in(a, "expires", 0u);

  (void)way_of(way, &kind);

  sdk_drop *d = new_drop(s, flag_in(a, "hosts"), kind);

  if (d == NULL) {
    return;
  }

  const sdk_contact *c = contact != NULL ? drop_contact(s->drops, contact) : NULL;
  int ok = expires == 0u || expires > drop_wall_ms();

  if (ok && c != NULL && !d->hosts) {
    memcpy(d->contact, c->id, sizeof(d->contact));
    standing_root(c, 0, root);
  } else {
    ok = ok && code != NULL && sdk_invite_read(code, &invite) == PUDN_SDK_OK && kept != NULL && pudn_is_digest_hex(kept, strlen(kept));
    memcpy(root, ok ? kept : "", ok ? sizeof(root) : 1u);
    memcpy(d->code, ok ? invite.code : "", ok ? sizeof(d->code) : 1u);
  }

  ok = ok && copy_optional(&d->note, text_in(a, "note")) == PUDN_SDK_OK && copy_optional(&d->folder, text_in(a, "downloadDir")) == PUDN_SDK_OK;

  for (const pudn_json_node *n = list_in(a, "objects"); ok && n != NULL; n = pudn_json_next(a->doc, n)) {
    ok = n->kind == PUDN_JSON_STRING && keep_object(d, n->text) != PUDN_SDK_ERR_OOM;
  }

  if (!ok || (d->way == WAY_GIVE && d->object_count == 0u && d->note == NULL)) {
    drop_release(d);

    return;
  }

  uint64_t uses = number_in(a, "uses", 1u);

  d->uses = uses == 0u || uses >= DROP_FOREVER ? DROP_FOREVER : (uint32_t)uses;
  d->expires = expires;
  d->take_all = flag_in(a, "takeAll");
  d->most_bytes = number_in(a, "mostBytes", 0u);
  d->confirm = flag_in(a, "confirm");
  d->remember = flag_in(a, "remember");
  memset(&hints, 0, sizeof(hints));
  hints.relay_count = relays_in(a, "relays", hints.relays);
  hints.peer_count = relays_in(a, "peers", hints.peers);
  snprintf(d->device, sizeof(d->device), "%s", text_in(a, "device") != NULL ? text_in(a, "device") : "");

  if (kind == WAY_MEET && open_inbox(d, d->hosts ? NULL : &hints) != PUDN_SDK_OK) {
    drop_release(d);

    return;
  }

  d->refs++;

  if (enlist(d, root) == PUDN_SDK_OK && !d->hosts) {
    (was_told(d) ? sdk_object_add_told : sdk_object_add_hints)(d->place, &hints);
  }

  drop_release(d);
}

/* Runs before any session thread starts and after the objects are back */
int32_t sdk_drops_open(pudn_session *s) {
  size_t len = 0u;

  s->drops = (sdk_drops *)calloc(1u, sizeof(*s->drops));

  char *path = sdk_join(s->state_dir, DROP_FILE);

  if (s->drops == NULL || path == NULL) {
    free(path);
    free(s->drops);
    s->drops = NULL;

    return PUDN_SDK_ERR_OOM;
  }

  pthread_mutex_init(&s->drops->lock, NULL);
  pthread_mutex_init(&s->drops->save_lock, NULL);
  snprintf(s->drops->kind, CIRCLE_KIND_BYTES, "%s", circle_kind("computer"));

  char *text = read_file(path, DROP_FILE_BYTES, &len);
  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, len) : NULL;

  if (doc == NULL && access(path, F_OK) == 0) {
    char *aside = sdk_join(s->state_dir, DROP_FILE ".damaged"); /* Kept for its owner, not overwritten */

    (void)(aside != NULL && rename(path, aside) == 0);
    free(aside);
  }

  if (doc != NULL) {
    typedef struct { const char *list; void (*restore)(pudn_session *s, const asked *a); } section;

    static const section SECTIONS[] = { { "contacts", restore_contact }, { "drops", restore_drop } };
    asked file = { s, doc, pudn_json_root(doc) };

    sdk_text_clean(s->drops->name, DROP_NAME_BYTES, text_in(&file, "name"), 0);

    if (text_in(&file, "device") != NULL) {
      snprintf(s->drops->kind, CIRCLE_KIND_BYTES, "%s", circle_kind(text_in(&file, "device")));
    }

    for (size_t i = 0u; i < sizeof(SECTIONS) / sizeof(SECTIONS[0]); ++i) {
      for (const pudn_json_node *n = list_in(&file, SECTIONS[i].list); n != NULL; n = pudn_json_next(doc, n)) {
        asked one = { s, doc, n };

        if (n->kind == PUDN_JSON_OBJECT) {
          SECTIONS[i].restore(s, &one);
        }
      }
    }
  }

  s->drops->dirty = 0;
  pudn_json_free(doc);
  free(text);
  free(path);

  return PUDN_SDK_OK;
}

/* After every thread of the session is gone */
void sdk_drops_close(pudn_session *s) {
  sdk_drops *all = s->drops;

  if (all == NULL) {
    return;
  }

  save(s);

  while (all->list != NULL) {
    sdk_drop *d = all->list;

    all->list = d->next;
    drop_release(d);
  }

  while (all->contacts != NULL) {
    sdk_contact *c = all->contacts;

    all->contacts = c->next;
    free(c);
  }

  pthread_mutex_destroy(&all->lock);
  pthread_mutex_destroy(&all->save_lock);
  free(all);
  s->drops = NULL;
}

void sdk_drops_tick(pudn_session *s) {
  uint64_t now = drop_wall_ms();
  uint32_t ended = 0u;
  sdk_drop **last = NULL;
  sdk_drop *gone = NULL;

  pthread_mutex_lock(&s->drops->lock);

  for (sdk_drop **p = &s->drops->list; *p != NULL; p = &(*p)->next) {
    sdk_drop *d = *p;

    if (!drop_is_live(d) && d->refs == 1u) {
      ++ended;
      last = p;
    }

    int busy = d->talking;

    for (const sdk_guest *g = d->guests; g != NULL; g = g->next) {
      busy |= guest_is_live(g);
    }

    if (d->expires != 0u && now >= d->expires && !busy) {
      drop_end(d, DROP_EXPIRED, NULL);
    }
  }

  if (ended > DROP_MOST_ENDED) {
    gone = *last;
    *last = gone->next;
  }

  pthread_mutex_unlock(&s->drops->lock);

  if (gone != NULL) {
    drop_release(gone);
  }

  save(s);
}
