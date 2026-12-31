/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What a person decides about single objects and about the line of downloads,
 * and what they can look at to decide it.
 */
#include <errno.h>
#include <stdio.h>
#include <sys/statvfs.h>
#include "asked.h"

#define MAP_CELLS 240u
#define MAP_FULL 9u
#define GOAL_MOST_PERCENT 1000000u
#define GOAL_MOST_SECONDS (10ull * 365u * 24u * 3600u)
#define PATIENCE_MOST_SECONDS 86400u

static const label WANTS[] = { { WANT_NOT, "skip" }, { WANT_LATE, "low" }, { WANT_USUAL, "normal" }, { WANT_EARLY, "high" } };
static const label PLACES[] = { { QUEUE_FIRST, "first" }, { QUEUE_EARLIER, "earlier" }, { QUEUE_LATER, "later" }, { QUEUE_LAST, "last" } };
static const label SOURCES[] = { { PEER_DIRECT, "direct" }, { PEER_RELAY, "relay" }, { PEER_WEB, "web" } };

const char *sdk_want_name(uint8_t want) { return NAME_OF(WANTS, want); }

static int value_of(const label *labels, size_t count, const char *name, int32_t *value) {
  for (size_t i = 0u; name != NULL && i < count; ++i) {
    if (strcmp(labels[i].name, name) == 0) {
      *value = labels[i].value;

      return 1;
    }
  }

  return 0;
}

#define VALUE_OF(labels, name, value) value_of((labels), sizeof(labels) / sizeof((labels)[0]), (name), (value))

/* A member that is missing is 0, and one that is no count is an error */
static int count_in(const asked *a, const char *key, uint64_t most, uint64_t *value) {
  *value = 0u;

  return pudn_json_get(a->doc, a->root, key) == NULL || (pudn_json_u64(a->doc, a->root, key, value) == PUDN_PLAYER_OK && *value <= most);
}

static int32_t set_limits(const asked *a, sdk_object *o) {
  uint64_t down = 0u;
  uint64_t up = 0u;

  if (!count_in(a, "download", INT64_MAX, &down) || !count_in(a, "upload", INT64_MAX, &up)) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_session_limit(a->session, o, down, up);

  return PUDN_SDK_OK;
}

static int32_t set_goal(const asked *a, sdk_object *o) {
  uint64_t ratio = 0u;
  uint64_t seconds = 0u;

  if (!count_in(a, "ratio", GOAL_MOST_PERCENT, &ratio) || !count_in(a, "seconds", GOAL_MOST_SECONDS, &seconds)) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_goal goal = { (uint32_t)ratio, seconds };

  if (o == NULL) {
    pthread_mutex_lock(&a->session->pace_lock);
    a->session->goal = goal;
    pthread_mutex_unlock(&a->session->pace_lock);

    return PUDN_SDK_OK;
  }

  pthread_mutex_lock(&o->lock);
  o->has_goal = !flag_in(a, "usual");
  o->goal = o->has_goal ? goal : (sdk_goal) { 0u, 0u };

  o->goal_met = 0;
  pthread_mutex_unlock(&o->lock);

  return PUDN_SDK_OK;
}

static int32_t set_rank(const asked *a, sdk_object *o) {
  int32_t want = WANT_USUAL;
  uint32_t files[PUDN_PLAYER_MAX_BUNDLE_FILES];
  uint32_t count = 0u;

  if (!VALUE_OF(WANTS, text_in(a, "priority"), &want)) {
    return PUDN_SDK_ERR_ARG;
  }

  if (!sdk_object_is_ready(o)) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  const pudn_json_node *list = pudn_json_get(a->doc, a->root, "files");

  for (const pudn_json_node *n = list_in(a, "files"); n != NULL; n = pudn_json_next(a->doc, n)) {
    int plain = n->kind == PUDN_JSON_NUMBER && n->len > 0u && n->len < 6u && strspn(n->text, "0123456789") >= n->len;
    uint32_t file = plain ? (uint32_t)strtoul(n->text, NULL, 10) : UINT32_MAX;

    if (file >= o->desc->file_count || count == PUDN_PLAYER_MAX_BUNDLE_FILES) {
      return PUDN_SDK_ERR_ARG;
    }

    files[count++] = file;
  }

  if (list != NULL && count == 0u) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_object_want(o, files, count, (sdk_want)want);
  sdk_transfer_start(o);

  return PUDN_SDK_OK;
}

static int32_t set_turn(const asked *a, sdk_object *o) {
  int32_t place = QUEUE_LAST;

  if (!VALUE_OF(PLACES, text_in(a, "to"), &place)) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_queue_move(o, (sdk_queue_place)place);

  return PUDN_SDK_OK;
}

static int32_t start_now(const asked *a, sdk_object *o) {
  (void)a;
  sdk_queue_hurry(o);
  sdk_session_wake(o);

  return PUDN_SDK_OK;
}

static int32_t start_check(const asked *a, sdk_object *o) {
  (void)a;

  if (!sdk_object_is_ready(o)) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  sdk_transfer_check(o);

  return PUDN_SDK_OK;
}

/* Whether the files fit there, when they cannot simply be renamed */
static int has_room(const char *folder, uint64_t bytes) {
  struct statvfs st;

  return statvfs(folder, &st) == 0 && (uint64_t)st.f_bavail * (uint64_t)st.f_frsize >= bytes;
}

static int is_far(const char *place, const char *folder) {
  struct stat here;
  struct stat there;

  return stat(place, &here) == 0 && stat(folder, &there) == 0 && here.st_dev != there.st_dev;
}

static int is_inside(const char *folder, const char *place) {
  size_t len = strlen(place);

  return strncmp(folder, place, len) == 0 && (folder[len] == '/' || folder[len] == '\0');
}

/* Where the files are. They may be on their way somewhere else just now, so it looks again. */
static int32_t find_files(sdk_object *o, char **found) {
  *found = NULL;

  for (unsigned i = 0u; i < 20u; ++i) {
    char *place = sdk_object_place(o);

    if (place == NULL) {
      return PUDN_SDK_OK;
    }

    *found = realpath(place, NULL);
    free(place);

    if (*found != NULL) {
      return PUDN_SDK_OK;
    }

    usleep(1000);
  }

  return PUDN_SDK_ERR_IO;
}

static int32_t start_move(const asked *a, sdk_object *o) {
  const char *folder = text_in(a, "folder");

  if (!o->owned || folder == NULL || folder[0] != '/') {
    return PUDN_SDK_ERR_ARG;
  }

  if (sdk_make_folder(folder) != PUDN_SDK_OK || access(folder, W_OK) != 0) {
    return PUDN_SDK_ERR_IO;
  }

  char *real = realpath(folder, NULL);
  char *found = NULL;
  int32_t rc = real != NULL ? find_files(o, &found) : PUDN_SDK_ERR_IO;

  if (found != NULL) {
    rc = is_inside(real, found) ? PUDN_SDK_ERR_ARG : is_far(found, real) && !has_room(real, o->desc->total_bytes) ? PUDN_SDK_ERR_LIMIT : PUDN_SDK_OK;
  }

  if (rc == PUDN_SDK_OK) {
    rc = sdk_transfer_move(o, real);
  }

  free(found);
  free(real);

  return rc;
}

static int32_t set_label(const asked *a, sdk_object *o) {
  const char *text = text_in(a, "label");

  if (text == NULL) {
    return PUDN_SDK_ERR_ARG;
  }

  pthread_mutex_lock(&o->lock);
  sdk_text_clean(o->label, sizeof(o->label), text, 0);
  pthread_mutex_unlock(&o->lock);

  return PUDN_SDK_OK;
}

static int32_t set_queue(const asked *a, sdk_object *o) {
  uint64_t most = 0u;
  uint64_t patience = 0u;

  (void)o;

  if (!count_in(a, "most", UINT32_MAX, &most) || !count_in(a, "patience", PATIENCE_MOST_SECONDS, &patience)) {
    return PUDN_SDK_ERR_ARG;
  }

  sdk_queue_limit(a->session, (uint32_t)most, patience * 1000u);

  return PUDN_SDK_OK;
}

typedef enum { ABOUT_OBJECT, ABOUT_SESSION, ABOUT_EITHER } manage_scope;

typedef struct {
  const char *name;
  manage_scope scope;
  int32_t (*run)(const asked *a, sdk_object *o);
} manage_action;

static const manage_action ACTIONS[] = {
  { "limits", ABOUT_OBJECT, set_limits }, { "goal", ABOUT_EITHER, set_goal }, { "rank", ABOUT_OBJECT, set_rank },
  { "turn", ABOUT_OBJECT, set_turn }, { "hurry", ABOUT_OBJECT, start_now }, { "check", ABOUT_OBJECT, start_check },
  { "move", ABOUT_OBJECT, start_move }, { "label", ABOUT_OBJECT, set_label }, { "queue", ABOUT_SESSION, set_queue }
};

static int32_t run_action(const manage_action *action, const asked *a, char **out) {
  const char *id = action->scope != ABOUT_SESSION ? text_in(a, "object") : NULL;

  if (id == NULL) {
    return action->scope == ABOUT_OBJECT ? PUDN_SDK_ERR_ARG : tell_ok(action->run(a, NULL), out);
  }

  sdk_object *o = sdk_object_find(a->session, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  int32_t rc = action->run(a, o);

  if (rc == PUDN_SDK_OK) {
    (void)sdk_persist_add(o);
    rc = pudn_session_object_json(a->session, o->id, out);
  }

  sdk_object_release(o);

  return rc;
}

/*
 * NAME
 *      pudn_session_manage - decide how an object is treated
 *
 * SYNOPSIS
 *      int32_t pudn_session_manage(pudn_session *session, const char *action,
 *                                  const char *request, char **out);
 *
 * DESCRIPTION
 *      The request is a JSON object, and so is the answer. What is decided about
 *      an object is kept with it. What is decided about the session, which is the
 *      queue and the usual goal, is for the program to set again the next time.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK, PUDN_SDK_ERR_NOT_FOUND for an object that is not
 *      here or not known well enough yet, PUDN_SDK_ERR_IO for a folder that
 *      cannot be used, or PUDN_SDK_ERR_LIMIT when the files do not fit there.
 */
int32_t pudn_session_manage(pudn_session *s, const char *action, const char *request, char **out) {
  int32_t rc = PUDN_SDK_ERR_ARG;

  if (s == NULL || action == NULL || request == NULL || out == NULL) {
    return rc;
  }

  *out = NULL;

  pudn_json_doc *doc = pudn_json_parse(request, strlen(request));
  asked a = { s, doc, doc != NULL ? pudn_json_root(doc) : NULL };

  if (doc != NULL && a.root->kind == PUDN_JSON_OBJECT) {
    for (size_t i = 0u; i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); ++i) {
      if (strcmp(ACTIONS[i].name, action) == 0) {
        rc = run_action(&ACTIONS[i], &a, out);
      }
    }
  }

  pudn_json_free(doc);

  return rc;
}

/* One digit for each stretch of the content, from nothing to all of it */
static void put_map(pudn_buf *b, const sdk_object *o) {
  uint32_t total = o->desc->block_count;
  uint32_t cells = total < MAP_CELLS ? total : MAP_CELLS;

  pudn_buf_text(b, ",\"map\":\"");

  for (uint32_t i = 0u; i < cells; ++i) {
    uint32_t from = (uint32_t)((uint64_t)total * i / cells);
    uint32_t to = (uint32_t)((uint64_t)total * (i + 1u) / cells);
    uint32_t here = 0u;

    for (uint32_t k = from; k < to; ++k) {
      here += o->have[k];
    }

    pudn_buf_printf(b, "%u", here * MAP_FULL / (to - from));
  }

  pudn_buf_text(b, "\"");
}

/* In hundredths: the whole copies, and the part of the blocks that are there once more */
static uint64_t count_copies(const sdk_object *o) {
  uint32_t total = o->desc->block_count;
  uint32_t least = UINT32_MAX;
  uint32_t more = 0u;

  for (uint32_t i = 0u; i < total; ++i) {
    uint32_t held = sdk_choice_holders(o->choice, i);

    least = held < least ? held : least;
  }

  for (uint32_t i = 0u; i < total; ++i) {
    more += sdk_choice_holders(o->choice, i) > least ? 1u : 0u;
  }

  return total > 0u ? (uint64_t)least * 100u + (uint64_t)more * 100u / total : 0u;
}

static void put_source(pudn_buf *b, const sdk_peer *p) {
  pudn_buf_printf(b, "{\"number\":%u", p->number);
  put_text(b, "kind", NAME_OF(SOURCES, p->kind));
  put_text(b, "address", p->address);
  put_flag(b, "active", p->active);
  put_flag(b, "banned", p->banned);
  put_u64(b, "failures", p->failures);
  put_u64(b, "givenBytes", p->gave_bytes);
  put_u64(b, "rate", p->active ? p->rank.speed : 0u);
  pudn_buf_text(b, "}");
}

/* The folder that holds the files, or that will hold them once they begin to arrive */
static void put_folder(pudn_buf *b, const sdk_object *o) {
  char *folder = sdk_strdup(o->path != NULL ? o->path : o->download_dir);
  char *slash = folder != NULL && o->path != NULL ? strrchr(folder, '/') : NULL;

  if (slash != NULL) {
    slash[slash == folder ? 1 : 0] = '\0';
  }

  pudn_buf_text(b, ",\"folder\":");
  pudn_buf_json(b, folder != NULL ? folder : "");
  free(folder);
}

int32_t pudn_session_details_json(pudn_session *s, const char *id, char **out) {
  pudn_buf b = { NULL, 0u, 0u, 0 };

  *out = NULL;

  sdk_object *o = sdk_object_find(s, id);

  if (o == NULL) {
    return PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_lock(&o->lock);
  pudn_buf_printf(&b, "{\"id\":\"%s\",\"sharedSeconds\":%llu,\"copies\":%llu", o->id, (unsigned long long)(o->shared_ms / 1000u),
                  (unsigned long long)(o->desc != NULL ? count_copies(o) : 0u));
  put_folder(&b, o);

  if (o->desc != NULL) {
    put_map(&b, o);
  } else {
    pudn_buf_text(&b, ",\"map\":\"\"");
  }

  pudn_buf_text(&b, ",\"sources\":[");

  for (uint32_t i = 0u; i < o->peer_count; ++i) {
    pudn_buf_text(&b, i > 0u ? "," : "");
    put_source(&b, &o->peers[i]);
  }

  pudn_buf_text(&b, "]}");
  pthread_mutex_unlock(&o->lock);
  sdk_object_release(o);

  return take_text(&b, out);
}
