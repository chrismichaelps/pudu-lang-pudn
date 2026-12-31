/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Remembers the latest reports of a session in a ring. A report that must make
 * room is added to the sums of its object first, so totals stay right however
 * long a session runs. What lasts, such as names and files, is not copied but
 * read from the objects when somebody asks.
 */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "engine.h"

#define RING_FIRST 256u             /* Reports there is room for, at first and at most */
#define RING_MOST 16384u
#define READ_MOST 4000u             /* Reports in one answer */
#define EPOCH_DIGITS 16u

typedef struct {
  uint64_t at;                      /* Microseconds since the session opened */
  uint32_t work;
  uint32_t kind;
  activity_facts facts;
} report;

/* Sums of what no longer is in the ring, for one source or one caller */
typedef struct {
  uint32_t party;
  uint32_t answers, spare, forged, failed;
  uint64_t bytes, checking;
  uint32_t state;                   /* The last DIAL, CONNECT, LOST or REST, 0 for none */
  activity_facts last;
} party_sum;

typedef struct {
  party_sum *list;
  uint32_t count, room;
} party_list;

typedef struct {
  uint32_t number;
  uint64_t began;
  uint16_t *origins;                /* Who brought each block, 0 for nobody seen */
  uint32_t blocks;
  party_list sources, callers;
  uint32_t left;
  uint64_t left_blocks, left_bytes;
} work_sum;

struct sdk_activity {
  pthread_mutex_t lock;
  char epoch[EPOCH_DIGITS + 1u];
  uint64_t opened;
  report *ring;
  uint32_t room;
  uint32_t count;
  uint64_t last;                    /* Number of the newest report */
  work_sum *works;                  /* In the order of their numbers */
  uint32_t work_count, work_room;
};

uint64_t sdk_activity_clock(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

sdk_activity *sdk_activity_open(void) {
  sdk_activity *a = (sdk_activity *)calloc(1u, sizeof(*a));

  if (a == NULL || sdk_random_hex(a->epoch, EPOCH_DIGITS) != PUDN_SDK_OK) {
    free(a);

    return NULL;
  }

  pthread_mutex_init(&a->lock, NULL);
  a->opened = sdk_activity_clock();

  return a;
}

static void work_clear(work_sum *w) {
  free(w->origins);
  free(w->sources.list);
  free(w->callers.list);
}

void sdk_activity_free(sdk_activity *a) {
  if (a == NULL) {
    return;
  }

  for (uint32_t i = 0u; i < a->work_count; ++i) {
    work_clear(&a->works[i]);
  }

  free(a->works);
  free(a->ring);
  pthread_mutex_destroy(&a->lock);
  free(a);
}

static work_sum *work_find(sdk_activity *a, uint32_t number) {
  uint32_t low = 0u;
  uint32_t high = a->work_count;

  while (low < high) {
    uint32_t middle = low + (high - low) / 2u;

    if (a->works[middle].number < number) {
      low = middle + 1u;
    } else {
      high = middle;
    }
  }

  return low < a->work_count && a->works[low].number == number ? &a->works[low] : NULL;
}

/* Two objects may begin at once, so the later number can come first */
static work_sum *work_add(sdk_activity *a, uint32_t number) {
  if (a->work_count == a->work_room) {
    uint32_t room = a->work_room > 0u ? a->work_room * 2u : 16u;
    work_sum *grown = (work_sum *)realloc(a->works, room * sizeof(*grown));

    if (grown == NULL) {
      return NULL;
    }

    a->works = grown;
    a->work_room = room;
  }

  uint32_t at = a->work_count++;

  for (; at > 0u && a->works[at - 1u].number > number; --at) {
    a->works[at] = a->works[at - 1u];
  }

  memset(&a->works[at], 0, sizeof(a->works[at]));
  a->works[at].number = number;

  return &a->works[at];
}

static void work_remove(sdk_activity *a, work_sum *w) {
  uint32_t at = (uint32_t)(w - a->works);

  work_clear(w);
  a->work_count--;
  memmove(w, w + 1, (a->work_count - at) * sizeof(*w));
}

static party_sum *party_of(party_list *l, uint32_t party) {
  for (uint32_t i = l->count; i > 0u; --i) {
    if (l->list[i - 1u].party == party) {
      return &l->list[i - 1u];
    }
  }

  if (l->count == l->room) {
    uint32_t room = l->room > 0u ? l->room * 2u : 4u;
    party_sum *grown = (party_sum *)realloc(l->list, room * sizeof(*grown));

    if (grown == NULL) {
      return NULL;
    }

    l->list = grown;
    l->room = room;
  }

  party_sum *p = &l->list[l->count++];

  memset(p, 0, sizeof(*p));
  p->party = party;

  return p;
}

static void fold_state(work_sum *w, const report *r) {
  party_sum *p = party_of(&w->sources, r->facts.party);

  if (p != NULL) {
    p->state = r->kind;
    p->last = r->facts;
  }
}

static void fold_answer(work_sum *w, const report *r) {
  party_sum *p = party_of(&w->sources, r->facts.party);

  if (p != NULL) {
    p->answers++;
    p->bytes += r->facts.size;
    p->checking += r->facts.spent;
    p->spare += r->facts.code == ANSWER_SPARE;
    p->forged += r->facts.code == ANSWER_FORGED;
  }
}

static void fold_unanswered(work_sum *w, const report *r) {
  party_sum *p = party_of(&w->sources, r->facts.party);

  if (p != NULL) {
    p->failed++;
  }
}

static void fold_sent(work_sum *w, const report *r) {
  party_sum *p = party_of(&w->callers, r->facts.party);

  if (p != NULL && r->kind == ACTIVITY_SENT) {
    p->answers++;
    p->bytes += r->facts.size;
  }
}

static void fold_left(work_sum *w, const report *r) {
  party_sum *p = party_of(&w->callers, r->facts.party);

  if (p != NULL) {
    w->left++;
    w->left_blocks += p->answers;
    w->left_bytes += p->bytes;
    *p = w->callers.list[--w->callers.count];
  }
}

static void put_ms(pudn_buf *b, uint64_t us) {
  pudn_buf_printf(b, "%llu.%03u", (unsigned long long)(us / 1000u), (unsigned)(us % 1000u));
}

static void put_field(pudn_buf *b, const char *name, const char *value) {
  pudn_buf_printf(b, "\"%s\":", name);
  pudn_buf_json(b, value);
}

static void tell_nothing(pudn_buf *b, const activity_facts *f) {
  (void)f;
  pudn_buf_text(b, "{}");
}

static void tell_source(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"source\":%u}", f->party);
}

static void tell_connect(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"source\":%u,\"others\":0,\"has\":%u}", f->party, f->index);
}

static void tell_lost(pudn_buf *b, const activity_facts *f) {
  int forged = f->code == PUDN_SDK_ERR_INTEGRITY;

  pudn_buf_printf(b, "{\"source\":%u,\"last\":%s,", f->party, forged ? "true" : "false");
  put_field(b, "reason", forged ? "It sent a false block." : pudn_sdk_error_text(f->code));
  pudn_buf_text(b, "}");
}

static void tell_ask(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"source\":%u,\"index\":%u,\"window\":%u}", f->party, f->index, f->size);
}

static void tell_answer(pudn_buf *b, const activity_facts *f) {
  static const char *const RESULTS[] = { [ANSWER_KEPT] = "kept", [ANSWER_SPARE] = "spare", [ANSWER_FORGED] = "forged" };

  pudn_buf_printf(b, "{\"source\":%u,\"index\":%u,\"bytes\":%u,\"checking\":", f->party, f->index, f->size);
  put_ms(b, f->spent);
  pudn_buf_printf(b, ",\"result\":\"%s\"}", RESULTS[f->code]);
}

static void tell_unanswered(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"source\":%u,\"index\":%u}", f->party, f->index);
}

static void tell_dropped(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"index\":%u}", f->index);
}

static void tell_wait(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"index\":%u,\"waited\":", f->index);
  put_ms(b, f->spent);
  pudn_buf_text(b, "}");
}

static void tell_caller(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"caller\":%u}", f->party);
}

static void tell_sent(pudn_buf *b, const activity_facts *f) {
  pudn_buf_printf(b, "{\"caller\":%u,\"index\":%u,\"bytes\":%u}", f->party, f->index, f->size);
}

/* What the object is called by others; empty until its content is known */
static void put_names(pudn_buf *b, sdk_object *o) {
  pudn_buf link = { NULL, 0u, 0u, 0 };

  (void)sdk_object_link(o, &link);
  put_field(b, "link", link.data != NULL ? link.data : "");
  pudn_buf_text(b, ",");
  pthread_mutex_lock(&o->lock);
  put_field(b, "root", o->link.root_hex);
  pthread_mutex_unlock(&o->lock);
  pudn_buf_free(&link);
}

static void show_begin(pudn_buf *b, sdk_object *o, const activity_facts *f) {
  (void)f;
  pudn_buf_text(b, "{\"kind\":\"engine\",");
  put_names(b, o);
  pudn_buf_text(b, ",");
  pthread_mutex_lock(&o->lock);
  put_field(b, "name", o->name);
  pthread_mutex_unlock(&o->lock);
  pudn_buf_text(b, "}");
}

/* A source that made room for another is told without its address */
static void show_source(pudn_buf *b, sdk_object *o, const activity_facts *f) {
  static const char *const ROUTES[] = { [PEER_DIRECT] = "peer", [PEER_RELAY] = "relay", [PEER_WEB] = "web" };

  pudn_buf_printf(b, "{\"source\":%u,", f->party);
  pthread_mutex_lock(&o->lock);

  uint32_t i = 0u;

  while (i < o->peer_count && o->peers[i].number != f->party) {
    ++i;
  }

  put_field(b, "kind", i < o->peer_count ? ROUTES[o->peers[i].kind] : "peer");
  pudn_buf_text(b, ",");
  put_field(b, "address", i < o->peer_count ? o->peers[i].address : "unknown");
  pthread_mutex_unlock(&o->lock);
  pudn_buf_text(b, "}");
}

static void show_state(pudn_buf *b, sdk_object *o, const activity_facts *f) {
  (void)f;
  pudn_buf_text(b, "{\"info\":{");
  pthread_mutex_lock(&o->lock);
  put_field(b, "state", pudn_state_name(o->state));
  pudn_buf_text(b, ",");
  put_field(b, "error", o->error);
  pudn_buf_printf(b, ",\"downloaded\":%s}}", o->owned ? "true" : "false");
  pthread_mutex_unlock(&o->lock);
}

/* Blocks are nearly all of one length, so equal neighbours are told once */
static void put_lengths(pudn_buf *b, const pudn_descriptor *d) {
  for (uint32_t i = 0u, end; i < d->block_count; i = end) {
    uint64_t length = d->offsets[i + 1u] - d->offsets[i];

    for (end = i + 1u; end < d->block_count && d->offsets[end + 1u] - d->offsets[end] == length; ++end) {
    }

    pudn_buf_printf(b, "%s[%llu,%u]", i > 0u ? "," : "", (unsigned long long)length, end - i);
  }
}

static void put_held(pudn_buf *b, const sdk_object *o, const work_sum *w) {
  int some = 0;
  uint32_t total = o->desc->block_count;

  for (uint32_t i = 0u, end; i < total; i = end) {
    int held = o->have[i] && (w->origins == NULL || w->origins[i] == 0u);

    for (end = i + 1u; end < total && held == (o->have[end] && (w->origins == NULL || w->origins[end] == 0u)); ++end) {
    }

    if (held) {
      pudn_buf_printf(b, "%s[%u,%u]", some ? "," : "", i, end - i);
      some = 1;
    }
  }
}

/* The caller holds the lock of the activity, which guards the origins */
static void show_ready(pudn_buf *b, sdk_object *o, const work_sum *w) {
  pudn_buf_text(b, "{");
  put_names(b, o);
  pudn_buf_text(b, ",");
  pthread_mutex_lock(&o->lock);

  const pudn_descriptor *d = o->desc;

  put_field(b, "name", d->name);
  pudn_buf_printf(b, ",\"size\":%llu,\"signed\":", (unsigned long long)d->total_bytes);

  if (d->is_signed) {
    pudn_buf_json(b, d->publisher_key);
  } else {
    pudn_buf_text(b, "null");
  }

  pudn_buf_text(b, ",\"blocks\":[");
  put_lengths(b, d);
  pudn_buf_text(b, "],\"held\":[");
  put_held(b, o, w);
  pudn_buf_text(b, "],\"files\":[");

  for (uint32_t i = 0u; i < d->file_count; ++i) {
    pudn_buf_text(b, i > 0u ? ",{" : "{");
    put_field(b, "path", d->files[i].rel_path);
    pudn_buf_printf(b, ",\"offset\":%llu,\"length\":%llu}", (unsigned long long)d->files[i].offset, (unsigned long long)d->files[i].length);
  }

  pudn_buf_text(b, "]}");
  pthread_mutex_unlock(&o->lock);
}

/*
 * What each kind is called, how it is told from its own numbers or shown from
 * its object, and how it is added to the sums when it leaves the ring
 */
typedef struct {
  const char *name;
  void (*tell)(pudn_buf *b, const activity_facts *f);
  void (*show)(pudn_buf *b, sdk_object *o, const activity_facts *f);
  void (*fold)(work_sum *w, const report *r);
} report_kind;

static const report_kind KINDS[ACTIVITY_KINDS] = {
  [ACTIVITY_BEGIN] = { "begin", NULL, show_begin, NULL },
  [ACTIVITY_SOURCE] = { "source", NULL, show_source, NULL },
  [ACTIVITY_READY] = { "ready", NULL, NULL, NULL },
  [ACTIVITY_STATE] = { "state", NULL, show_state, NULL },
  [ACTIVITY_CLOSE] = { "close", tell_nothing, NULL, NULL },
  [ACTIVITY_DIAL] = { "dial", tell_source, NULL, fold_state },
  [ACTIVITY_CONNECT] = { "connect", tell_connect, NULL, fold_state },
  [ACTIVITY_LOST] = { "lost", tell_lost, NULL, fold_state },
  [ACTIVITY_REST] = { "rest", tell_source, NULL, fold_state },
  [ACTIVITY_ASK] = { "ask", tell_ask, NULL, NULL },
  [ACTIVITY_ANSWER] = { "answer", tell_answer, NULL, fold_answer },
  [ACTIVITY_UNANSWERED] = { "unanswered", tell_unanswered, NULL, fold_unanswered },
  [ACTIVITY_DROPPED] = { "dropped", tell_dropped, NULL, NULL },
  [ACTIVITY_WAIT] = { "wait", tell_wait, NULL, NULL },
  [ACTIVITY_CALLER] = { "caller", tell_caller, NULL, fold_sent },
  [ACTIVITY_SENT] = { "sent", tell_sent, NULL, fold_sent },
  [ACTIVITY_LEFT] = { "left", tell_caller, NULL, fold_left }
};

/* Whether a kind is read from its object, and so told anew to whoever starts */
static int is_lasting(uint32_t kind) {
  return KINDS[kind].tell == NULL;
}

/* Reports are numbered from 1; the ring holds the last count of them */
static report *report_at(const sdk_activity *a, uint64_t number) {
  return &a->ring[(number - 1u) % a->room];
}

static void make_room(sdk_activity *a) {
  if (a->count < a->room) {
    return;
  }

  if (a->room < RING_MOST) {
    uint32_t room = a->room > 0u ? a->room * 4u : RING_FIRST;
    report *grown = (report *)malloc(room * sizeof(*grown));

    if (grown != NULL) {
      for (uint64_t n = a->last - a->count + 1u; n <= a->last; ++n) {
        grown[(n - 1u) % room] = *report_at(a, n);
      }

      free(a->ring);
      a->ring = grown;
      a->room = room;

      return;
    }
  }

  if (a->room > 0u) {
    const report *old = report_at(a, a->last - a->count + 1u);
    work_sum *w = work_find(a, old->work);

    if (w != NULL && KINDS[old->kind].fold != NULL) {
      KINDS[old->kind].fold(w, old);
    }

    a->count--;
  }
}

static void note(sdk_activity *a, uint32_t work, activity_kind kind, const activity_facts *facts) {
  make_room(a);

  if (a->room > 0u) {
    a->last++;
    a->count++;
    *report_at(a, a->last) = (report) { sdk_activity_clock() - a->opened, work, (uint32_t)kind, *facts };
  }
}

/* Remember who brought a block, so it can be told after its report is gone */
static void set_origin(work_sum *w, const sdk_object *o, uint32_t block, uint32_t party) {
  if (w->origins == NULL && party != 0u) {
    w->blocks = o->desc->block_count;
    w->origins = (uint16_t *)calloc(w->blocks, sizeof(*w->origins));
  }

  if (w->origins != NULL && block < w->blocks) {
    w->origins[block] = party < UINT16_MAX ? (uint16_t)party : UINT16_MAX;
  }
}

/* From here on the object is followed; its number was given when it was made */
void sdk_activity_begin(sdk_object *o) {
  static const activity_facts NONE = { 0u, 0u, 0u, 0u, 0 };
  sdk_activity *a = o->session->activity;

  pthread_mutex_lock(&a->lock);

  work_sum *w = work_add(a, o->work);

  if (w != NULL) {
    w->began = sdk_activity_clock() - a->opened;
    note(a, o->work, ACTIVITY_BEGIN, &NONE);
    note(a, o->work, ACTIVITY_STATE, &NONE);

    if (sdk_object_is_ready(o)) {
      note(a, o->work, ACTIVITY_READY, &NONE);
    }
  }

  pthread_mutex_unlock(&a->lock);
}

/* An object that is not followed yet, or no longer, is left out */
void sdk_activity_note(sdk_object *o, activity_kind kind, activity_facts facts) {
  sdk_activity *a = o->session->activity;

  pthread_mutex_lock(&a->lock);

  work_sum *w = work_find(a, o->work);

  if (w != NULL) {
    if (kind == ACTIVITY_ANSWER && facts.code == ANSWER_KEPT) {
      set_origin(w, o, facts.index, facts.party);
    } else if (kind == ACTIVITY_DROPPED) {
      set_origin(w, o, facts.index, 0u);
    }

    note(a, o->work, kind, &facts);

    if (kind == ACTIVITY_CLOSE) {
      work_remove(a, w);
    }
  }

  pthread_mutex_unlock(&a->lock);
}

static void put_head(pudn_buf *b, int *some, uint64_t number, uint64_t at, uint32_t work, uint32_t kind) {
  pudn_buf_printf(b, "%s{\"number\":%llu,\"at\":", *some ? "," : "", (unsigned long long)number);
  put_ms(b, at);
  pudn_buf_printf(b, ",\"work\":%u,\"event\":\"%s\",\"detail\":", work, KINDS[kind].name);
  *some = 1;
}

static void put_lasting(pudn_buf *b, int *some, uint64_t number, uint64_t at, uint32_t kind, sdk_object *o, const work_sum *w, const activity_facts *f) {
  put_head(b, some, number, at, o->work, kind);

  if (kind == ACTIVITY_READY) {
    show_ready(b, o, w);
  } else {
    KINDS[kind].show(b, o, f);
  }

  pudn_buf_text(b, "}");
}

/* Everything that lasts about one object, for a reader that starts */
static void put_work(pudn_buf *b, int *some, sdk_object *o, const work_sum *w) {
  activity_facts f = { 0u, 0u, 0u, 0u, 0 };
  uint32_t numbers[SDK_MAX_PEERS];
  uint32_t count = 0u;

  put_lasting(b, some, 0u, w->began, ACTIVITY_BEGIN, o, w, &f);
  pthread_mutex_lock(&o->lock);

  for (; count < o->peer_count; ++count) {
    numbers[count] = o->peers[count].number;
  }

  pthread_mutex_unlock(&o->lock);

  for (uint32_t i = 0u; i < count; ++i) {
    f.party = numbers[i];
    put_lasting(b, some, 0u, w->began, ACTIVITY_SOURCE, o, w, &f);
  }

  if (sdk_object_is_ready(o)) {
    put_lasting(b, some, 0u, w->began, ACTIVITY_READY, o, w, &f);
  }

  put_lasting(b, some, 0u, w->began, ACTIVITY_STATE, o, w, &f); /* Last, for readers wait for it to take the sums in */
}

static void put_sums(pudn_buf *b, const work_sum *w) {
  int some = 0;

  pudn_buf_printf(b, "\"%u\":{\"origins\":[", w->number);

  for (uint32_t i = 0u, end; w->origins != NULL && i < w->blocks; i = end) {
    for (end = i + 1u; end < w->blocks && w->origins[end] == w->origins[i]; ++end) {
    }

    pudn_buf_printf(b, "%s[%u,%u]", i > 0u ? "," : "", (unsigned)w->origins[i], end - i);
  }

  pudn_buf_text(b, "],\"sources\":{");

  for (uint32_t i = 0u; i < w->sources.count; ++i) {
    const party_sum *p = &w->sources.list[i];

    pudn_buf_printf(b, "%s\"%u\":{\"answers\":%u,\"bytes\":%llu,\"spare\":%u,\"forged\":%u,\"failed\":%u,\"checking\":", i > 0u ? "," : "",
                    p->party, p->answers, (unsigned long long)p->bytes, p->spare, p->forged, p->failed);
    put_ms(b, p->checking);
    pudn_buf_text(b, "}");
  }

  pudn_buf_text(b, "},\"states\":{");

  for (uint32_t i = 0u; i < w->sources.count; ++i) {
    const party_sum *p = &w->sources.list[i];

    if (p->state != 0u) {
      pudn_buf_printf(b, "%s\"%u\":[\"%s\",", some ? "," : "", p->party, KINDS[p->state].name);
      KINDS[p->state].tell(b, &p->last);
      pudn_buf_text(b, "]");
      some = 1;
    }
  }

  pudn_buf_text(b, "},\"callers\":{");

  for (uint32_t i = 0u; i < w->callers.count; ++i) {
    const party_sum *p = &w->callers.list[i];

    pudn_buf_printf(b, "%s\"%u\":{\"blocks\":%u,\"bytes\":%llu}", i > 0u ? "," : "", p->party, p->answers, (unsigned long long)p->bytes);
  }

  pudn_buf_printf(b, "},\"gone\":{\"count\":%u,\"blocks\":%llu,\"bytes\":%llu},\"info\":null}", w->left,
                  (unsigned long long)w->left_blocks, (unsigned long long)w->left_bytes);
}

static sdk_object *listed(sdk_object **list, uint32_t count, uint32_t work) {
  for (uint32_t i = 0u; i < count; ++i) {
    if (list[i]->work == work) {
      return list[i];
    }
  }

  return NULL;
}

/*
 * NAME
 *      pudn_session_activity_json - tell what happened after a report
 *
 * DESCRIPTION
 *      Gives the reports later than number since, for a reader that passes back
 *      the epoch and last of the answer before. One that starts, or fell so far
 *      behind that reports it has not seen are gone, gets fresh as true: every
 *      object anew with its sums, and then the reports that are still here.
 *      more is true when another call would give further reports at once.
 */
int32_t pudn_session_activity_json(pudn_session *s, uint64_t since, const char *epoch, char **out) {
  if (s == NULL || epoch == NULL || out == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_activity *a = s->activity;
  pudn_buf b = { NULL, 0u, 0u, 0 };
  uint32_t count = 0u;
  int some = 0;

  *out = NULL;
  pthread_mutex_lock(&a->lock);

  sdk_object **list = sdk_object_snapshot(s, &count);
  uint64_t gone = a->last - a->count;
  int fresh = since == 0u || since < gone || since > a->last || strcmp(epoch, a->epoch) != 0;
  uint64_t from = fresh ? gone : since;
  uint64_t to = a->last - from > READ_MOST ? from + READ_MOST : a->last;

  pudn_buf_printf(&b, "{\"version\":1,\"epoch\":\"%s\",\"fresh\":%s,\"started\":0,\"now\":", a->epoch, fresh ? "true" : "false");
  put_ms(&b, sdk_activity_clock() - a->opened);
  pudn_buf_printf(&b, ",\"last\":%llu,\"more\":%s,\"events\":[", (unsigned long long)to, to < a->last ? "true" : "false");

  for (uint32_t i = 0u; fresh && i < count; ++i) {
    const work_sum *w = work_find(a, list[i]->work);

    if (w != NULL) {
      put_work(&b, &some, list[i], w);
    }
  }

  for (uint64_t n = from + 1u; n <= to; ++n) {
    const report *r = report_at(a, n);

    if (!is_lasting(r->kind)) {
      put_head(&b, &some, n, r->at, r->work, r->kind);
      KINDS[r->kind].tell(&b, &r->facts);
      pudn_buf_text(&b, "}");
    } else if (!fresh) {
      sdk_object *o = listed(list, count, r->work);
      const work_sum *w = o != NULL ? work_find(a, r->work) : NULL;

      if (w != NULL) {
        put_lasting(&b, &some, n, r->at, r->kind, o, w, &r->facts);
      }
    }
  }

  pudn_buf_text(&b, "],\"before\":{");

  for (uint32_t i = 0u; fresh && i < a->work_count; ++i) {
    pudn_buf_text(&b, i > 0u ? "," : "");
    put_sums(&b, &a->works[i]);
  }

  pudn_buf_text(&b, "}}");
  pthread_mutex_unlock(&a->lock);
  sdk_object_snapshot_free(list, count);

  if (b.failed) {
    pudn_buf_free(&b);

    return PUDN_SDK_ERR_OOM;
  }

  *out = b.data;

  return PUDN_SDK_OK;
}
