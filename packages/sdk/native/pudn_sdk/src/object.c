/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * One shared or downloading object: lifetime, state, verified block access, and
 * the peers known for it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "engine.h"

#define READ_WAIT_MS 30000u
#define READ_POLL_MS 500

typedef struct {
  int32_t state;
  const char *name;
} state_label;

static const state_label STATE_LABELS[] = {
  { PUDN_STATE_QUEUED, "queued" }, { PUDN_STATE_HASHING, "hashing" }, { PUDN_STATE_RESOLVING, "resolving" },
  { PUDN_STATE_DOWNLOADING, "downloading" }, { PUDN_STATE_VERIFYING, "verifying" },
  { PUDN_STATE_SEEDING, "seeding" }, { PUDN_STATE_PAUSED, "paused" }, { PUDN_STATE_ERROR, "error" },
  { PUDN_STATE_PARTIAL, "partial" }, { PUDN_STATE_MOVING, "moving" }
};

const char *pudn_state_name(int32_t state) {
  for (size_t i = 0u; i < sizeof(STATE_LABELS) / sizeof(STATE_LABELS[0]); ++i) {
    if (STATE_LABELS[i].state == state) {
      return STATE_LABELS[i].name;
    }
  }

  return "unknown";
}

sdk_object *sdk_object_new(pudn_session *s) {
  sdk_object *o = (sdk_object *)calloc(1u, sizeof(*o));

  if (o == NULL || sdk_random_hex(o->id, PUDN_SDK_ID_BYTES - 1u) != PUDN_SDK_OK) {
    free(o);

    return NULL;
  }

  o->session = s;
  o->work = atomic_fetch_add(&s->works, 1u) + 1u;
  o->refs = 1u;
  o->turn.side = QUEUE_OUT;
  pthread_mutex_init(&o->lock, NULL);
  pthread_cond_init(&o->changed, NULL);

  return o;
}

void sdk_object_free(sdk_object *o) {
  if (o == NULL) {
    return;
  }

  pudn_descriptor_free(o->desc);
  sdk_edits_free(o->edits);
  free(o->json);
  free(o->index);
  free(o->path);
  free(o->part);
  free(o->download_dir);
  free(o->have);
  free(o->in_flight);
  free(o->asked_at);
  free(o->want);
  free(o->ranks);
  free(o->moves_to);
  free(o->peers);
  sdk_choice_free(o->choice);
  pthread_cond_destroy(&o->changed);
  pthread_mutex_destroy(&o->lock);
  free(o);
}

void sdk_object_retain(sdk_object *o) {
  pthread_mutex_lock(&o->session->lock);
  o->refs++;
  pthread_mutex_unlock(&o->session->lock);
}

void sdk_object_release(sdk_object *o) {
  pudn_session *s = o->session;

  pthread_mutex_lock(&s->lock);

  int last = --o->refs == 0u;

  pthread_mutex_unlock(&s->lock);

  if (last) {
    sdk_object_free(o);
  }
}

/* Look up by session id, or by object ID; the caller releases the result */
sdk_object *sdk_object_find(pudn_session *s, const char *id) {
  size_t prefix = sizeof(PUDN_OBJECT_ID_PREFIX) - 1u;

  pthread_mutex_lock(&s->lock);

  sdk_object *o = s->objects;

  for (; o != NULL; o = o->next) {
    if (strcmp(o->id, id) == 0) {
      break;
    }

    if (strncmp(id, PUDN_OBJECT_ID_PREFIX, prefix) == 0) {
      pthread_mutex_lock(&o->lock);

      int match = strcmp(o->link.root_hex, id + prefix) == 0;

      pthread_mutex_unlock(&o->lock);

      if (match) {
        break;
      }
    }
  }

  if (o != NULL) {
    o->refs++;
  }

  pthread_mutex_unlock(&s->lock);

  return o;
}

sdk_object **sdk_object_snapshot(pudn_session *s, uint32_t *count) {
  pthread_mutex_lock(&s->lock);

  sdk_object **list = (sdk_object **)calloc((size_t)s->object_count + 1u, sizeof(*list));

  *count = 0u;

  for (sdk_object *o = s->objects; list != NULL && o != NULL; o = o->next) {
    o->refs++;
    list[(*count)++] = o;
  }

  pthread_mutex_unlock(&s->lock);

  return list;
}

sdk_object **sdk_object_meetings(pudn_session *s, uint32_t *count) {
  uint32_t places = 0u;

  *count = 0u;
  pthread_mutex_lock(&s->lock);

  for (const sdk_object *o = s->places; o != NULL; o = o->next) {
    ++places;
  }

  sdk_object **list = (sdk_object **)calloc((size_t)places + s->object_count + 1u, sizeof(*list));
  sdk_object *const heads[] = { s->places, s->objects };

  for (size_t i = 0u; list != NULL && i < sizeof(heads) / sizeof(heads[0]); ++i) {
    for (sdk_object *o = heads[i]; o != NULL; o = o->next) {
      o->refs++;
      list[(*count)++] = o;
    }
  }

  pthread_mutex_unlock(&s->lock);

  return list;
}

/* The caller gets a reference of its own beside the one of the list */
sdk_object *sdk_place_open(pudn_session *s, const char *root_hex, place_kind kind) {
  sdk_object *o = sdk_object_new(s);

  if (o == NULL) {
    return NULL;
  }

  o->place = kind;
  memcpy(o->link.root_hex, root_hex, sizeof(o->link.root_hex));
  snprintf(o->link.object_id, sizeof(o->link.object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, root_hex);
  o->state = PUDN_STATE_RESOLVING;
  o->refs = 2u;

  for (uint32_t i = 0u; kind != PLACE_OURS && i < s->own_relays; ++i) {
    sdk_object_add_peer(o, s->relays[i], PEER_RELAY);
  }

  pthread_mutex_lock(&s->lock);
  o->next = s->places;
  s->places = o;
  pthread_mutex_unlock(&s->lock);

  return o;
}

void sdk_place_share(sdk_object *place) {
  pthread_mutex_lock(&place->lock);
  place->place = PLACE_SHARED;
  pthread_mutex_unlock(&place->lock);
}

/* Nobody finds it from now on; the caller's reference stays */
void sdk_place_close(sdk_object *place) {
  pudn_session *s = place->session;

  pthread_mutex_lock(&s->lock);

  sdk_object **p = &s->places;

  while (*p != NULL && *p != place) {
    p = &(*p)->next;
  }

  int listed = *p != NULL;

  if (listed) {
    *p = place->next;
  }

  pthread_mutex_unlock(&s->lock);

  if (listed) {
    sdk_object_release(place);
  }
}

int sdk_object_meets_at(sdk_object *o, uint32_t relay) {
  pthread_mutex_lock(&o->lock);

  int meets = relay < o->session->own_relays || (o->lent >> relay & 1u) != 0u;

  pthread_mutex_unlock(&o->lock);

  return meets;
}

/*
 * Let one object be met at a relay that is not ours, and tell that relay of
 * nothing else. One that somebody else named stays so until the person here
 * names it too.
 */
void sdk_object_lend(sdk_object *o, const char *relay, int told) {
  pudn_session *s = o->session;
  pudn_endpoint ep;
  char text[PUDN_NET_ENDPOINT_BYTES];

  if (pudn_endpoint_parse(relay, &ep) != PUDN_PLAYER_OK) {
    return;
  }

  pudn_endpoint_format(&ep, text);
  pthread_mutex_lock(&s->lock);

  uint32_t i = 0u;

  while (i < s->relay_count && strcmp(s->relays[i], text) != 0) {
    ++i;
  }

  if (i == s->relay_count && i < SDK_MAX_RELAYS) {
    memcpy(s->relays[i], text, sizeof(text));
    atomic_store(&s->relay_told[i], told);
    s->relay_count++; /* Readers look at the entry only after this */
  }

  if (i < SDK_MAX_RELAYS) {
    if (!told) {
      atomic_store(&s->relay_told[i], 0);
    }

    pthread_mutex_lock(&o->lock);
    o->lent |= i < s->own_relays ? 0u : 1u << i;
    pthread_mutex_unlock(&o->lock);
  }

  pthread_mutex_unlock(&s->lock);
}

void sdk_object_snapshot_free(sdk_object **list, uint32_t count) {
  for (uint32_t i = 0u; i < count; ++i) {
    sdk_object_release(list[i]);
  }

  free(list);
}

static int cmp_slot(const void *a, const void *b) {
  return memcmp(((const digest_slot *)a)->digest, ((const digest_slot *)b)->digest, 64u);
}

/* Takes ownership of desc and json, also on failure */
int32_t sdk_object_set_descriptor(sdk_object *o, pudn_descriptor *desc, char *json, size_t len) {
  digest_slot *index = (digest_slot *)malloc((size_t)desc->block_count * sizeof(*index));
  uint8_t *have = (uint8_t *)calloc(desc->block_count, 1u);
  uint8_t *in_flight = (uint8_t *)calloc(desc->block_count, 1u);
  uint64_t *asked_at = (uint64_t *)calloc(desc->block_count, sizeof(*asked_at));
  uint8_t *want = (uint8_t *)malloc(desc->block_count);
  uint8_t *ranks = (uint8_t *)malloc((size_t)desc->file_count + 1u);
  sdk_choice *choice = sdk_choice_new(desc->block_count);
  pudn_parsed_uri uri;

  if (index == NULL || have == NULL || in_flight == NULL || asked_at == NULL || want == NULL || ranks == NULL || choice == NULL || pudn_publish_link(desc, json, len, &uri) != PUDN_PLAYER_OK) {
    free(index);
    free(have);
    free(in_flight);
    free(asked_at);
    free(want);
    free(ranks);
    sdk_choice_free(choice);
    free(json);
    pudn_descriptor_free(desc);

    return PUDN_SDK_ERR_OOM;
  }

  for (uint32_t i = 0u; i < desc->block_count; ++i) {
    memcpy(index[i].digest, desc->digests[i], 65u);
    index[i].block = i;
  }

  qsort(index, desc->block_count, sizeof(*index), cmp_slot);
  pthread_mutex_lock(&o->lock);
  memcpy(o->link.object_id, uri.object_id, sizeof(uri.object_id));
  memcpy(o->link.root_hex, uri.root_hex, sizeof(uri.root_hex));
  memcpy(o->link.meta_hex, uri.meta_hex, sizeof(uri.meta_hex));
  memcpy(o->link.name, uri.name, sizeof(uri.name));
  snprintf(o->name, sizeof(o->name), "%s", desc->name);
  o->index = index;
  o->have = have;
  o->in_flight = in_flight;
  o->asked_at = asked_at;
  memset(want, WANT_USUAL, desc->block_count);
  memset(ranks, WANT_USUAL, desc->file_count);
  o->want = want;
  o->ranks = ranks;
  o->choice = choice;
  o->json = json;
  o->json_len = len;
  o->desc = desc;

  for (uint32_t i = 0u; i < desc->block_count; ++i) {
    if (desc->offsets[i] == desc->offsets[i + 1u]) {
      o->have[i] = 1u; /* An empty block is complete by definition */
      o->done_blocks++;
    }

    sdk_object_sort(o, i);
  }

  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
  atomic_store(&o->session->dirty, 1);

  return PUDN_SDK_OK;
}

void sdk_object_set_state(sdk_object *o, int32_t state, const char *error) {
  pthread_mutex_lock(&o->lock);
  o->state = state;
  snprintf(o->error, sizeof(o->error), "%s", error != NULL ? error : "");
  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
  sdk_activity_note(o, ACTIVITY_STATE, (activity_facts) { 0 });
  atomic_store(&o->session->dirty, 1);
}

int sdk_object_stopped(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int stopped = o->paused || o->yields || o->removed || o->state == PUDN_STATE_ERROR || atomic_load(&o->session->stopping);

  pthread_mutex_unlock(&o->lock);

  return stopped;
}

/* Whether the descriptor is known */
int sdk_object_is_ready(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int ready = o->desc != NULL;

  pthread_mutex_unlock(&o->lock);

  return ready;
}

/* An object is offered once it has at least one block to give */
int sdk_object_is_offered(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  int offered = o->place != PLACE_NONE ? o->place != PLACE_THEIRS : o->desc != NULL && !o->paused && !o->removed && o->state != PUDN_STATE_ERROR && o->done_blocks > 0u;

  pthread_mutex_unlock(&o->lock);

  return offered;
}

void sdk_object_sort(sdk_object *o, uint32_t block) {
  static const choice_order ORDERS[] = {
    [WANT_NOT] = CHOICE_USUAL, [WANT_LATE] = CHOICE_LATE, [WANT_USUAL] = CHOICE_USUAL, [WANT_EARLY] = CHOICE_EARLY
  };

  sdk_choice_prefer(o->choice, block, ORDERS[o->want[block]]);
  sdk_choice_set(o->choice, block, o->have[block] || !o->want[block] ? CHOICE_NONE : o->in_flight[block] > 0u ? CHOICE_ASKED : CHOICE_FREE);
}

/* Returns whether that changed anything */
int sdk_object_mark(sdk_object *o, uint32_t block, int have) {
  uint64_t len = o->desc->offsets[block + 1u] - o->desc->offsets[block];
  int changed = 0;

  pthread_mutex_lock(&o->lock);

  if (have && !o->have[block]) {
    o->have[block] = 1u;
    o->done_blocks++;
    o->done_bytes += len;
    changed = 1;
  } else if (!have && o->have[block] && len > 0u) {
    o->have[block] = 0u;
    o->done_blocks--;
    o->done_bytes -= len;
    changed = 1;
  }

  sdk_object_sort(o, block);
  pthread_cond_broadcast(&o->changed);
  pthread_mutex_unlock(&o->lock);
  atomic_store(&o->session->dirty, 1);

  if (changed && !have) {
    sdk_activity_note(o, ACTIVITY_DROPPED, (activity_facts) { .index = block });
  }

  return changed;
}

uint32_t sdk_object_read_ahead(const sdk_object *o) {
  uint32_t size = o->desc->max_block_bytes > 0u ? o->desc->max_block_bytes : 1u;
  uint32_t blocks = SDK_READ_AHEAD_BYTES / size;

  return blocks > SDK_READ_AHEAD_BLOCKS ? blocks : SDK_READ_AHEAD_BLOCKS;
}

/* A block is wanted as much as the file of it that is wanted most. The object is locked. */
static void want_blocks(sdk_object *o) {
  const pudn_descriptor *d = o->desc;

  memset(o->want, WANT_NOT, d->block_count);

  for (uint32_t i = 0u; i < d->file_count; ++i) {
    const pudn_bundle_file *f = &d->files[i];

    if (f->length > 0u && o->ranks[i] != WANT_NOT) {
      uint32_t last = pudn_descriptor_block_at(d, f->offset + f->length - 1u);

      for (uint32_t b = pudn_descriptor_block_at(d, f->offset); b <= last; ++b) {
        o->want[b] = o->want[b] > o->ranks[i] ? o->want[b] : o->ranks[i];
      }
    }
  }
}

static void sort_all(sdk_object *o) {
  for (uint32_t b = 0u; b < o->desc->block_count; ++b) {
    sdk_object_sort(o, b);
  }

  pthread_cond_broadcast(&o->changed);
}

void sdk_object_want(sdk_object *o, const uint32_t *files, uint32_t count, sdk_want want) {
  pthread_mutex_lock(&o->lock);

  for (uint32_t i = 0u; i < (count > 0u ? count : o->desc->file_count); ++i) {
    o->ranks[count > 0u ? files[i] : i] = (uint8_t)want;
  }

  want_blocks(o);
  sort_all(o);
  pthread_mutex_unlock(&o->lock);
  atomic_store(&o->session->dirty, 1);
}

/* Want exactly the listed files, each as much as before; none listed means all */
void sdk_object_select(sdk_object *o, const uint32_t *files, uint32_t count) {
  pthread_mutex_lock(&o->lock);

  uint32_t total = o->desc->file_count;
  uint8_t *chosen = (uint8_t *)calloc((size_t)total + 1u, 1u);

  for (uint32_t i = 0u; chosen != NULL && i < count; ++i) {
    chosen[files[i]] = 1u;
  }

  for (uint32_t i = 0u; chosen != NULL && i < total; ++i) {
    uint8_t rank = o->ranks[i] != WANT_NOT ? o->ranks[i] : WANT_USUAL;

    o->ranks[i] = count == 0u || chosen[i] ? rank : WANT_NOT;
  }

  free(chosen);
  want_blocks(o);
  sort_all(o);
  pthread_mutex_unlock(&o->lock);
  atomic_store(&o->session->dirty, 1);
}

static int is_flagged(const pudn_descriptor *d, const pudn_bundle_file *f, const uint8_t *flags) {
  uint32_t last = f->length > 0u ? pudn_descriptor_block_at(d, f->offset + f->length - 1u) : 0u;
  int all = 1;

  for (uint32_t b = f->length > 0u ? pudn_descriptor_block_at(d, f->offset) : 1u; b <= last; ++b) {
    all = all && flags[b];
  }

  return all;
}

void sdk_object_restore_wants(sdk_object *o, const char *ranks, const uint8_t *flags) {
  const pudn_descriptor *d = o->desc;
  size_t len = ranks != NULL ? strlen(ranks) : 0u;

  pthread_mutex_lock(&o->lock);

  for (uint32_t i = 0u; i < d->file_count; ++i) {
    char c = i < len ? ranks[i] : is_flagged(d, &d->files[i], flags) ? '0' + WANT_USUAL : '0';

    o->ranks[i] = (uint8_t)(c >= '0' && c <= '0' + WANT_EARLY ? c - '0' : WANT_USUAL);
  }

  want_blocks(o);

  for (uint32_t b = 0u; b < d->block_count; ++b) {
    o->want[b] = !flags[b] ? WANT_NOT : o->want[b] != WANT_NOT ? o->want[b] : WANT_USUAL;
  }

  sort_all(o);
  pthread_mutex_unlock(&o->lock);
}

int32_t sdk_object_find_block(const sdk_object *o, const char *digest, uint32_t *block) {
  digest_slot key;

  memcpy(key.digest, digest, 64u);
  key.digest[64] = '\0';

  const digest_slot *hit = (const digest_slot *)bsearch(&key, o->index, o->desc->block_count, sizeof(key), cmp_slot);

  if (hit == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  *block = hit->block;

  return PUDN_SDK_OK;
}

static char *content_root(sdk_object *o) {
  pthread_mutex_lock(&o->lock);

  const char *root = o->part != NULL ? o->part : o->path;
  char *copy = root != NULL ? sdk_strdup(root) : NULL;

  pthread_mutex_unlock(&o->lock);

  return copy;
}

/*
 * NAME
 *      sdk_object_read_block - read and verify one block this session holds
 *
 * DESCRIPTION
 *      The digest is checked on every read. When stored bytes no longer match,
 *      a downloaded object forgets the block and fetches it again; a shared one
 *      stops with an error, because the user changed the original.
 */
int32_t sdk_object_read_block(sdk_object *o, uint32_t block, uint8_t *out) {
  int32_t rc = PUDN_SDK_ERR_IO;
  char *root = content_root(o);

  for (int attempt = 0; attempt < 2 && root != NULL; ++attempt) {
    rc = sdk_storage_read(o->desc, root, o->edits, block, out);

    if (rc == PUDN_SDK_OK) {
      break;
    }

    char *now = content_root(o);
    int moved = now != NULL && strcmp(now, root) != 0; /* Finished while we read */

    free(root);
    root = now;

    if (!moved) {
      break;
    }
  }

  free(root);

  if (rc == PUDN_SDK_OK) {
    return rc;
  }

  if (!o->owned) {
    sdk_object_set_state(o, PUDN_STATE_ERROR, "The shared files changed or moved. Share them again.");

    return rc;
  }

  sdk_object_mark(o, block, 0);
  sdk_transfer_start(o);

  return rc;
}

static void wait_changed(sdk_object *o, int ms) {
  struct timespec until;

  clock_gettime(CLOCK_REALTIME, &until);
  until.tv_nsec += (long)ms * 1000000L;
  until.tv_sec += until.tv_nsec / 1000000000L;
  until.tv_nsec %= 1000000000L;
  (void)pthread_cond_timedwait(&o->changed, &o->lock, &until);
}

/* Ask for a block and wait until it is on disk */
static int32_t await_block(sdk_object *o, uint32_t block) {
  uint64_t deadline = sdk_now_ms() + READ_WAIT_MS;
  int32_t rc = PUDN_SDK_ERR_NET;
  int unselected = 0;

  pthread_mutex_lock(&o->lock);

  for (uint32_t i = block; i < o->desc->block_count && i <= block + sdk_object_read_ahead(o); ++i) {
    unselected |= !o->want[i]; /* Reading a file is a request for it */
    o->want[i] = o->want[i] != WANT_NOT ? o->want[i] : WANT_USUAL;
    sdk_object_sort(o, i);
  }

  pthread_mutex_unlock(&o->lock);

  if (unselected) {
    sdk_transfer_start(o);
  }

  if (o->turn.side == QUEUE_WAITS) {
    sdk_queue_hurry(o); /* Somebody looks at it now */
  }

  uint64_t asked = sdk_activity_clock();
  int waited = 0;

  pthread_mutex_lock(&o->lock);

  while (!o->removed && !atomic_load(&o->session->stopping) && o->state != PUDN_STATE_ERROR) {
    o->cursor_at = sdk_now_ms();

    if (o->cursor != block || o->cursor_since == 0u) {
      o->cursor_since = o->cursor_at;
      o->cursor = block;
    }

    if (o->have[block]) {
      rc = PUDN_SDK_OK;
      break;
    }

    if (o->paused || o->cursor_at >= deadline) {
      break;
    }

    waited = 1;
    wait_changed(o, READ_POLL_MS);
  }

  pthread_mutex_unlock(&o->lock);

  if (waited) {
    sdk_activity_note(o, ACTIVITY_WAIT, (activity_facts) { .index = block, .spent = (uint32_t)(sdk_activity_clock() - asked) });
  }

  return rc;
}

/* A pudn_range_reader_fn over an sdk_reader */
int32_t sdk_reader_read(void *user, uint64_t offset, size_t len, uint8_t *out) {
  sdk_reader *r = (sdk_reader *)user;
  const pudn_descriptor *desc = r->object->desc;

  if (offset > desc->total_bytes || len > desc->total_bytes - offset) {
    return PUDN_SDK_ERR_ARG;
  }

  if (r->data == NULL && (r->data = (uint8_t *)malloc((size_t)desc->max_block_bytes + 1u)) == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  while (len > 0u) {
    uint32_t block = pudn_descriptor_block_at(desc, offset);

    if (!r->valid || r->block != block) {
      r->valid = 0;

      int32_t rc = await_block(r->object, block);

      if (rc == PUDN_SDK_OK) {
        rc = sdk_object_read_block(r->object, block, r->data);
      }

      if (rc != PUDN_SDK_OK) {
        return rc;
      }

      r->block = block;
      r->valid = 1;
    }

    size_t skip = (size_t)(offset - desc->offsets[block]);
    size_t take = (size_t)(desc->offsets[block + 1u] - offset);

    take = take < len ? take : len;
    memcpy(out, r->data + skip, take);
    out += take;
    offset += take;
    len -= take;
  }

  return PUDN_SDK_OK;
}

void sdk_reader_free(sdk_reader *r) {
  free(r->data);
  r->data = NULL;
  r->valid = 0;
}

typedef struct {
  peer_kind kind;
  int (*read)(const sdk_object *o, const char *address, char out[PUDN_URI_SOURCE_BYTES]);
} address_kind;

static int read_endpoint(const sdk_object *o, const char *address, char out[PUDN_URI_SOURCE_BYTES]) {
  pudn_endpoint ep;

  (void)o;

  if (pudn_endpoint_parse(address, &ep) != PUDN_PLAYER_OK) {
    return 0;
  }

  pudn_endpoint_format(&ep, out);

  return 1;
}

static int read_direct(const sdk_object *o, const char *address, char out[PUDN_URI_SOURCE_BYTES]) {
  pudn_endpoint ep;

  return read_endpoint(o, address, out) && pudn_endpoint_parse(out, &ep) == PUDN_PLAYER_OK &&
         (ep.port != o->session->peer_port || !pudn_net_is_local(ep.host));
}

static int read_web(const sdk_object *o, const char *address, char out[PUDN_URI_SOURCE_BYTES]) {
  (void)o;

  if (!pudn_web_address_is_valid(address)) {
    return 0;
  }

  memcpy(out, address, strlen(address) + 1u);

  return 1;
}

static const address_kind ADDRESS_KINDS[] = { { PEER_DIRECT, read_direct }, { PEER_RELAY, read_endpoint }, { PEER_WEB, read_web } };

static int read_address(const sdk_object *o, const char *address, peer_kind kind, char out[PUDN_URI_SOURCE_BYTES]) {
  for (size_t i = 0u; i < sizeof(ADDRESS_KINDS) / sizeof(ADDRESS_KINDS[0]); ++i) {
    if (ADDRESS_KINDS[i].kind == kind) {
      return ADDRESS_KINDS[i].read(o, address, out);
    }
  }

  return 0;
}

/* Remember a peer unless it is this session or already known */
/* Marks that turn the direction of text can make a name look like another */
static size_t hidden_mark(const unsigned char *p) {
  if (p[0] == 0xE2u && p[1] == 0x80u && (p[2] == 0x8Eu || p[2] == 0x8Fu || (p[2] >= 0xA8u && p[2] <= 0xAEu))) {
    return 3u;
  }

  if (p[0] == 0xE2u && p[1] == 0x81u && p[2] >= 0xA6u && p[2] <= 0xA9u) {
    return 3u;
  }

  return p[0] == 0xC2u && p[1] >= 0x80u && p[1] < 0xA0u ? 2u : 0u;
}

/* Text of others, fit to be shown: valid, short, and without anything that commands a screen */
void sdk_text_clean(char *out, size_t cap, const char *text, int lines) {
  size_t n = 0u;

  out[0] = '\0';

  if (text == NULL || !pudn_text_is_utf8(text)) {
    return;
  }

  for (const unsigned char *p = (const unsigned char *)text; *p != '\0';) {
    size_t skip = hidden_mark(p);
    size_t len = *p < 0x80u ? 1u : *p < 0xE0u ? 2u : *p < 0xF0u ? 3u : 4u;

    if (skip > 0u || ((*p < 0x20u || *p == 0x7Fu) && !(lines && *p == '\n'))) {
      p += skip > 0u ? skip : 1u;
      continue;
    }

    if (n + len >= cap) {
      break;
    }

    memcpy(out + n, p, len);
    n += len;
    p += len;
  }

  out[n] = '\0';
}

/* Of the name to the letter: one with hidden marks is never the clean one that was shown */
void sdk_terms(const char *name, uint64_t bytes, uint32_t files, char out[65]) {
  char text[384];
  int len = snprintf(text, sizeof(text), "%llu|%u|%.300s", (unsigned long long)bytes, files, name);

  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, out);
}

/* One that the person here set up, or chose to meet others at */
int sdk_relay_is_ours(pudn_session *s, const char *relay) {
  for (uint32_t i = 0u; i < s->relay_count; ++i) {
    if (strcmp(s->relays[i], relay) == 0) {
      return !atomic_load(&s->relay_told[i]);
    }
  }

  return 0;
}

/* One empty entry after the last, 0 when there is no memory. Most objects know few peers */
static int make_room(sdk_object *o) {
  if (o->peer_count == o->peer_room) {
    uint32_t room = o->peer_room == 0u ? 2u : o->peer_room * 2u;
    sdk_peer *peers = (sdk_peer *)realloc(o->peers, room * sizeof(*peers));

    if (peers == NULL) {
      return 0;
    }

    o->peers = peers;
    o->peer_room = room;
  }

  memset(&o->peers[o->peer_count], 0, sizeof(o->peers[0]));

  return 1;
}

static void add_peer(sdk_object *o, const char *address, peer_kind kind, int told) {
  char text[PUDN_URI_SOURCE_BYTES] = "";

  if (!read_address(o, address, kind, text)) {
    return;
  }

  uint32_t number = 0u;

  pthread_mutex_lock(&o->lock);

  uint32_t i = 0u;

  while (i < o->peer_count && (o->peers[i].kind != kind || strcmp(o->peers[i].address, text) != 0)) {
    ++i;
  }

  /* When full, a peer that keeps failing makes room */
  if (i == o->peer_count && i == SDK_MAX_PEERS) {
    for (i = 0u; i < SDK_MAX_PEERS && (o->peers[i].active || o->peers[i].failures < 3u || o->peers[i].banned); ++i) {
    }

    if (i < SDK_MAX_PEERS) {
      memset(&o->peers[i], 0, sizeof(o->peers[i]));
    }
  } else if (i == o->peer_count) {
    i = make_room(o) ? o->peer_count++ : SDK_MAX_PEERS;
  }

  if (i < SDK_MAX_PEERS && o->peers[i].address[0] == '\0') {
    memcpy(o->peers[i].address, text, sizeof(text));
    o->peers[i].kind = kind;
    o->peers[i].told = told;
    o->peers[i].number = number = ++o->peer_numbers;
    pthread_cond_broadcast(&o->changed);
  }

  pthread_mutex_unlock(&o->lock);

  if (number != 0u) {
    sdk_activity_note(o, ACTIVITY_SOURCE, (activity_facts) { .party = number });
  }
}

void sdk_object_add_peer(sdk_object *o, const char *address, peer_kind kind) {
  add_peer(o, address, kind, 0);
}

/* Remember every place a link names */
static void add_hints(sdk_object *o, const pudn_parsed_uri *link, int told) {
  for (uint32_t i = 0u; i < link->peer_count; ++i) {
    add_peer(o, link->peers[i], PEER_DIRECT, told);
  }

  for (uint32_t i = 0u; i < link->relay_count; ++i) {
    add_peer(o, link->relays[i], PEER_RELAY, told && !sdk_relay_is_ours(o->session, link->relays[i]));
  }

  for (uint32_t i = 0u; i < link->source_count; ++i) {
    add_peer(o, link->sources[i], PEER_WEB, told);
  }
}

void sdk_object_add_hints(sdk_object *o, const pudn_parsed_uri *link) {
  add_hints(o, link, 0);
}

void sdk_object_add_told(sdk_object *o, const pudn_parsed_uri *link) {
  add_hints(o, link, 1);
}

void sdk_object_share_ways(sdk_object *from, sdk_object *to) {
  sdk_peer *list = (sdk_peer *)calloc(SDK_MAX_PEERS, sizeof(*list));
  uint32_t count = 0u;

  if (list == NULL) {
    return;
  }

  pthread_mutex_lock(&from->lock);

  for (uint32_t i = 0u; i < from->peer_count; ++i) {
    if (!from->peers[i].banned && from->peers[i].kind != PEER_WEB) {
      list[count++] = from->peers[i];
    }
  }

  pthread_mutex_unlock(&from->lock);

  for (uint32_t i = 0u; i < count; ++i) {
    add_peer(to, list[i].address, list[i].kind, list[i].told);

    if (list[i].kind == PEER_RELAY) {
      sdk_object_lend(to, list[i].address, list[i].told);
    }
  }

  free(list);
}

void sdk_object_info(sdk_object *o, pudn_object_info *out) {
  memset(out, 0, sizeof(*out));
  pthread_mutex_lock(&o->lock);
  memcpy(out->id, o->id, sizeof(out->id));
  out->state = o->state;
  memcpy(out->object_id, o->link.object_id, sizeof(out->object_id));
  memcpy(out->name, o->name, sizeof(out->name));
  memcpy(out->error, o->error, sizeof(out->error));
  out->done_bytes = o->desc != NULL ? o->done_bytes : o->hashed_bytes;
  out->checked_bytes = o->state == PUDN_STATE_VERIFYING ? o->hashed_bytes : 0u;
  out->done_blocks = o->done_blocks;

  if (o->desc != NULL) {
    out->is_signed = o->desc->is_signed;
    memcpy(out->publisher_key, o->desc->publisher_key, sizeof(out->publisher_key));
    out->total_bytes = o->desc->total_bytes;
    out->block_count = o->desc->block_count;
    out->file_count = o->desc->file_count;
  }

  out->peers_known = o->peer_count;
  out->peers_active = o->workers;
  out->down_rate = o->down_rate;
  out->up_rate = o->up_rate;
  out->uploaded_bytes = o->uploaded;
  out->location = o->location;
  out->cleaned_files = o->cleaned;
  out->unchecked_files = o->unchecked;
  memcpy(out->label, o->label, sizeof(out->label));
  out->added_at = o->added_at;
  out->finished_at = o->finished_at;
  out->has_goal = o->has_goal;
  out->goal_met = o->goal_met;
  out->goal_ratio = o->goal.ratio;
  out->goal_seconds = o->goal.seconds;
  pthread_mutex_unlock(&o->lock);
  out->turn = o->turn.turn;
  pthread_mutex_lock(&o->session->pace_lock);
  out->download_limit = o->limit[0];
  out->upload_limit = o->limit[1];
  pthread_mutex_unlock(&o->session->pace_lock);
}

static void add_link_peer(pudn_parsed_uri *link, const char *address) {
  for (uint32_t i = 0u; i < link->peer_count; ++i) {
    if (strcmp(link->peers[i], address) == 0) {
      return;
    }
  }

  if (link->peer_count < PUDN_URI_MAX_PEERS) {
    snprintf(link->peers[link->peer_count++], sizeof(link->peers[0]), "%s", address);
  }
}

#define OWN_HOST_MS 2000u

static int own_host(pudn_session *s, char host[PUDN_NET_HOST_BYTES]) {
  sdk_own_host *own = &s->own_host;
  uint64_t now = sdk_now_ms();

  pthread_mutex_lock(&own->lock);

  if (own->asked_at == 0u || now - own->asked_at >= OWN_HOST_MS) {
    own->known = pudn_net_lan_address(own->host) == PUDN_PLAYER_OK;
    own->asked_at = now;
  }

  int known = own->known;

  if (known) {
    memcpy(host, own->host, sizeof(own->host));
  }

  pthread_mutex_unlock(&own->lock);

  return known;
}

/* How others reach whatever this session has to give */
void sdk_object_ways(sdk_object *o, pudn_parsed_uri *link) {
  pudn_session *s = o->session;
  pudn_endpoint self;
  char text[PUDN_NET_ENDPOINT_BYTES];

  link->peer_count = 0u;
  link->relay_count = 0u;
  self.port = s->peer_port;
  snprintf(self.host, sizeof(self.host), "%s", PUDN_PLAYER_LOOPBACK_HOST);

  uint16_t mapped = sdk_router_port(s->router);

  if (s->advertise[0] != '\0') {
    add_link_peer(link, s->advertise);
  } else if (mapped != 0u && sdk_directory_seen_as(s->directory, self.host)) {
    self.port = mapped;
    pudn_endpoint_format(&self, text);
    add_link_peer(link, text);
    self.port = s->peer_port;
    snprintf(self.host, sizeof(self.host), "%s", PUDN_PLAYER_LOOPBACK_HOST);
  }

  if (s->local_only || own_host(s, self.host)) {
    pudn_endpoint_format(&self, text);
    add_link_peer(link, text);
  }

  for (uint32_t i = 0u; i < s->relay_count && link->relay_count < PUDN_URI_MAX_RELAYS; ++i) {
    if (sdk_object_meets_at(o, i)) {
      snprintf(link->relays[link->relay_count++], sizeof(link->relays[0]), "%s", s->relays[i]);
    }
  }
}

int32_t sdk_object_link(sdk_object *o, pudn_buf *out) {
  pudn_parsed_uri link;

  pthread_mutex_lock(&o->lock);

  int known = o->link.root_hex[0] != '\0';
  int resolved = o->desc != NULL;

  link = o->link;
  pthread_mutex_unlock(&o->lock);

  if (!known) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  if (resolved) {
    sdk_object_ways(o, &link);
  }

  return pudn_link_format(&link, out);
}
