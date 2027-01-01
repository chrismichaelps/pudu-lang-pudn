/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Commands that send to people and receive from them.
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <unistd.h>
#include "cli.h"
#include "drop.h"

#define LOOK_US 250000

#define SHOWN_NAME_BYTES (DROP_NAME_BYTES + CIRCLE_MARK_BYTES + 1u)

static const char SAME_NAME[] = "Several have this name. Use the id that pudn contacts or pudn drops --json shows.";

/* The one drop this command is about, looked up again and again */
typedef struct {
  char *text;
  pudn_json_doc *doc;
  const pudn_json_node *root;
} drops_view;

static void close_view(drops_view *v) {
  pudn_json_free(v->doc);
  free(v->text);
}

static int open_view(drops_view *v) {
  memset(v, 0, sizeof(*v));

  int status = call_daemon("GET", "/drops", NULL, &v->text);

  v->doc = status == 200 && v->text != NULL ? pudn_json_parse(v->text, strlen(v->text)) : NULL;
  v->root = v->doc != NULL ? pudn_json_root(v->doc) : NULL;

  if (v->doc == NULL) {
    close_view(v);
  }

  return v->doc != NULL;
}

static const pudn_json_node *first_of(const drops_view *v, const pudn_json_node *node, const char *key) {
  const pudn_json_node *list = node == NULL ? NULL : pudn_json_get(v->doc, node, key);

  return list != NULL && list->kind == PUDN_JSON_ARRAY ? pudn_json_first(v->doc, list) : NULL;
}

static const pudn_json_node *with_text(const drops_view *v, const char *list, const char *key, const char *value) {
  const pudn_json_node *n = first_of(v, v->root, list);

  while (n != NULL && strcmp(text_of(v->doc, n, key), value) != 0) {
    n = pudn_json_next(v->doc, n);
  }

  return n;
}

static const char *or_somebody(const char *name) {
  return name[0] != '\0' ? name : "Somebody";
}

/*
 * One line typed after the question was shown. What was typed before it was
 * meant for something else, and only a whole yes is a yes.
 */
static int typed_yes(void) {
  char line[8] = "";
  size_t len = 0u;
  char c = '\0';

  if (isatty(STDIN_FILENO)) {
    (void)tcflush(STDIN_FILENO, TCIFLUSH);
  }

  while (read(STDIN_FILENO, &c, 1u) == 1 && c != '\n') {
    if (len < sizeof(line) - 1u) {
      line[len] = c;
    }

    ++len;
  }

  return c == '\n' && len < sizeof(line) && (strcasecmp(line, "y") == 0 || strcasecmp(line, "yes") == 0);
}

/* Show what is offered or who came, and take a yes or a no */
static int decide(const cli_args *a, const drops_view *v, const pudn_json_node *guest, int gives) {
  char size[24];

  print_clean(stderr, or_somebody(text_of(v->doc, guest, "name")));
  fprintf(stderr, gives ? " wants what you give.\n" : " sends you:\n");

  for (const pudn_json_node *n = first_of(v, guest, "items"); n != NULL; n = pudn_json_next(v->doc, n)) {
    fputs("  ", stderr);
    print_clean(stderr, text_of(v->doc, n, "name"));
    fprintf(stderr, "  %s\n", human(number(v->doc, n, "bytes"), size));
  }

  if (text_of(v->doc, guest, "note")[0] != '\0' && !gives) {
    fputs("  ", stderr);
    print_clean(stderr, text_of(v->doc, guest, "note"));
    fputc('\n', stderr);
  }

  if (a->yes) {
    return 1;
  }

  fprintf(stderr, gives ? "Go on? [y/N] " : "Take it? [y/N] ");
  fflush(stderr);

  return typed_yes();
}

static int answer(const cli_args *a, const char *guest, int accept) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  char *to = a->to != NULL && accept ? absolute(a->to) : NULL;

  pudn_buf_printf(&body, "{\"guest\":\"%s\",\"accept\":%s,\"remember\":%s", guest, accept ? "true" : "false", a->remember ? "true" : "false");

  if (to != NULL) {
    pudn_buf_text(&body, ",\"downloadDir\":");
    pudn_buf_json(&body, to);
  }

  pudn_buf_text(&body, "}");

  int rc = body.failed ? fail("Out of memory.") : request("POST", "/drops/answer", body.data, &text);

  free(to);
  free(text);
  pudn_buf_free(&body);

  return rc;
}

static uint64_t total_of(const drops_view *v, const pudn_json_node *guest) {
  uint64_t total = 0u;

  for (const pudn_json_node *n = first_of(v, guest, "items"); n != NULL; n = pudn_json_next(v->doc, n)) {
    total += number(v->doc, n, "bytes");
  }

  return total;
}

static void show_moving(const drops_view *v, const pudn_json_node *guest) {
  char done[24], all[24];

  if (isatty(2)) {
    fprintf(stderr, "\r\033[K%s  %s of %s", text_of(v->doc, guest, "state"), human(number(v->doc, guest, "movedBytes"), done), human(total_of(v, guest), all));
  }
}

static void print_taken(const drops_view *v, const pudn_json_node *guest) {
  for (const pudn_json_node *n = first_of(v, guest, "items"); n != NULL; n = pudn_json_next(v->doc, n)) {
    char path[64];
    char *text = NULL;

    snprintf(path, sizeof(path), "/objects/%s", text_of(v->doc, n, "object"));

    char *where = call_daemon("GET", path, NULL, &text) == 200 ? member(text, "path") : NULL;

    if (where != NULL) {
      print_clean(stdout, where);
      putchar('\n');
    }

    free(where);
    free(text);
  }
}

static const int ENDINGS[] = { SIGINT, SIGTERM, SIGHUP, SIGQUIT };

/* Let an interrupt also end the wait for an answer that is being typed */
static void heed_interrupt(void) {
  struct sigaction act;

  memset(&act, 0, sizeof(act));
  act.sa_handler = on_signal;
  (void)sigemptyset(&act.sa_mask);

  for (size_t i = 0u; i < sizeof(ENDINGS) / sizeof(ENDINGS[0]); ++i) {
    (void)sigaction(ENDINGS[i], &act, NULL);
  }
}

static void ignore_interrupt(void) {
  for (size_t i = 0u; i < sizeof(ENDINGS) / sizeof(ENDINGS[0]); ++i) {
    (void)signal(ENDINGS[i], SIG_IGN);
  }
}

/* Ask the person here and pass the answer on; one who leaves has not answered */
static void settle(const cli_args *a, const drops_view *v, const pudn_json_node *guest, int gives) {
  int yes = decide(a, v, guest, gives);

  if (!g_stop) {
    (void)answer(a, text_of(v->doc, guest, "id"), yes);
  }
}

static void show_check(const drops_view *v, const pudn_json_node *guest) {
  print_clean(stderr, or_somebody(text_of(v->doc, guest, "name")));
  fprintf(stderr, " is there. Both screens show %s when nobody is in between.\n", text_of(v->doc, guest, "check"));
}

/* Go with one drop to its end. A code taken by nobody ends by itself. */
static int accompany(const cli_args *a, const char *id, int gives) {
  char shown[8] = "";               /* The digits, told as soon as somebody is there */

  heed_interrupt();

  while (!g_stop) {
    drops_view v;
    int rc = -1;

    if (!open_view(&v)) {
      if (g_stop) {
        break;
      }

      return fail("The daemon stopped.");
    }

    const pudn_json_node *d = with_text(&v, "drops", "id", id);
    const pudn_json_node *guest = d != NULL ? first_of(&v, d, "guests") : NULL;
    const char *state = guest != NULL ? text_of(v.doc, guest, "state") : "";
    const char *ended = d != NULL ? text_of(v.doc, d, "state") : "closed";
    const char *check = guest != NULL ? text_of(v.doc, guest, "check") : "";

    if (check[0] != '\0' && strcmp(check, shown) != 0) {
      snprintf(shown, sizeof(shown), "%s", check);
      show_check(&v, guest);
    }

    if (strcmp(state, "asking") == 0) {
      settle(a, &v, guest, gives);
    } else if (strcmp(state, "moving") == 0) {
      show_moving(&v, guest);
    } else if (strcmp(state, "delivered") == 0 || strcmp(state, "passed") == 0) {
      fprintf(stderr, "%s%s\n", isatty(2) ? "\r\033[K" : "", strcmp(state, "delivered") == 0 ? "Everything arrived." : "Passed on. The transfer goes on by itself.");

      if (!gives) {
        print_taken(&v, guest);
      }

      rc = 0;
    } else if (strcmp(ended, "waiting") != 0 && strcmp(ended, "calling") != 0) {
      const char *why = d != NULL ? text_of(v.doc, d, "error") : "";

      rc = fail(why[0] != '\0' ? why : strcmp(ended, "declined") == 0 ? "They said no." : strcmp(ended, "expired") == 0 ? "Nobody came in time." : "It was closed.");
    }

    close_view(&v);

    if (rc >= 0) {
      return rc;
    }

    usleep(LOOK_US);
  }

  fprintf(stderr, "\nIt goes on in the background.\n");

  return 130;
}

/* A name as it is shown: with the mark when several have it */
static const char *shown_name(const drops_view *v, const pudn_json_node *device, char out[SHOWN_NAME_BYTES]) {
  const char *mark = text_of(v->doc, device, "mark");

  snprintf(out, SHOWN_NAME_BYTES, mark[0] != '\0' ? "%s %s" : "%s", or_somebody(text_of(v->doc, device, "name")), mark);

  return out;
}

/* One who came, and what was told about them already */
typedef struct {
  char id[PUDN_SDK_ID_BYTES];
  char name[SHOWN_NAME_BYTES];
  int checked;
  int ended;
  int seen;
} known_one;

/* The entry for this id, or a new one in the place of somebody who is gone */
static known_one *know(known_one *known, uint32_t most, const char *id) {
  known_one *room = NULL;

  for (uint32_t i = 0u; i < most; ++i) {
    if (strcmp(known[i].id, id) == 0) {
      return &known[i];
    }

    room = known[i].id[0] == '\0' ? &known[i] : room;
  }

  if (room != NULL) {
    snprintf(room->id, sizeof(room->id), "%s", id);
  }

  return room;
}

static void tell_arrival(const drops_view *v, const pudn_json_node *guest) {
  const char *note = text_of(v->doc, guest, "note");

  print_clean(stderr, or_somebody(text_of(v->doc, guest, "name")));
  fputs(note[0] != '\0' ? " sent: " : " sent this.", stderr);
  print_clean(stderr, note);
  fputc('\n', stderr);
  print_taken(v, guest);
  fflush(stdout);
}

static void tell_failure(const drops_view *v, const pudn_json_node *guest) {
  const char *why = text_of(v->doc, guest, "error");

  print_clean(stderr, or_somebody(text_of(v->doc, guest, "name")));
  fputs(" is gone, and it did not arrive. ", stderr);
  print_clean(stderr, why);
  fputc('\n', stderr);
}

/* Ask about one guest and tell what came of it, each thing once. 1 when a person was asked. */
static int attend_guest(const cli_args *a, const drops_view *v, const pudn_json_node *guest, known_one *known) {
  const char *state = text_of(v->doc, guest, "state");

  if (!known->checked && text_of(v->doc, guest, "check")[0] != '\0') {
    known->checked = 1;
    show_check(v, guest);
  }

  if (strcmp(state, "asking") == 0) {
    settle(a, v, guest, 0);

    return 1;
  }

  if (!known->ended && strcmp(state, "delivered") == 0) {
    known->ended = 1;
    tell_arrival(v, guest);
  } else if (!known->ended && strcmp(state, "failed") == 0) {
    known->ended = 1;
    tell_failure(v, guest);
  }

  return 0;
}

/* Everybody who came to this place. What was seen is old after a question, so it ends there. */
static void attend(const cli_args *a, const drops_view *v, const pudn_json_node *drop, known_one known[DROP_MOST_GUESTS]) {
  for (const pudn_json_node *n = first_of(v, drop, "guests"); n != NULL; n = pudn_json_next(v->doc, n)) {
    known_one *one = know(known, DROP_MOST_GUESTS, text_of(v->doc, n, "id"));

    if (one != NULL) {
      one->seen = 1;
    }
  }

  for (const pudn_json_node *n = first_of(v, drop, "guests"); n != NULL && !g_stop; n = pudn_json_next(v->doc, n)) {
    known_one *one = know(known, DROP_MOST_GUESTS, text_of(v->doc, n, "id"));

    if (one != NULL && attend_guest(a, v, n, one)) {
      break;
    }
  }
}

static void forget_unseen(known_one *known, uint32_t most) {
  for (uint32_t i = 0u; i < most; ++i) {
    if (!known[i].seen) {
      memset(&known[i], 0, sizeof(known[i]));
    }

    known[i].seen = 0;
  }
}

/* Devices that are there and cannot be sent to look like nobody, unless it is said */
static void tell_unreachable(uint64_t count) {
  if (count > 0u) {
    fprintf(stderr, "%llu more %s here, but cannot be reached from this one: they use other relays. Start all of them with the same --relay.\n",
            (unsigned long long)count, count == 1u ? "device is" : "devices are");
  }
}

static void tell_device(const char *name, const char *kind, const char *what) {
  print_clean(stderr, name);
  fprintf(stderr, kind[0] != '\0' ? " (%s) %s.\n" : "%s %s.\n", kind, what);
}

/* Tell who came to the circle and who left it */
static void watch_devices(const drops_view *v, const pudn_json_node *circle, known_one known[CIRCLE_MOST_DEVICES]) {
  for (const pudn_json_node *n = first_of(v, circle, "devices"); n != NULL; n = pudn_json_next(v->doc, n)) {
    known_one *one = know(known, CIRCLE_MOST_DEVICES, text_of(v->doc, n, "id"));

    if (one != NULL) {
      (void)shown_name(v, n, one->name);

      if (!one->checked) {
        tell_device(one->name, text_of(v->doc, n, "device"), "is here");
      }

      one->checked = one->seen = 1;
    }
  }

  for (uint32_t i = 0u; i < CIRCLE_MOST_DEVICES; ++i) {
    if (known[i].id[0] != '\0' && !known[i].seen) {
      tell_device(known[i].name, "", "left");
    }
  }

  forget_unseen(known, CIRCLE_MOST_DEVICES);
}

static int close_drop(const char *id) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;

  pudn_buf_printf(&body, "{\"drop\":\"%s\"}", id);

  int rc = body.failed ? fail("Out of memory.") : request("POST", "/drops/close", body.data, &text);

  free(text);
  pudn_buf_free(&body);

  return rc;
}

/*
 * Stay with a box or a circle, take from everybody who comes, and close it at
 * the end. However the command is made to end, the place does not outlive it.
 */
static int keep_open(const cli_args *a, const char *id) {
  known_one guests[DROP_MOST_GUESTS];
  known_one devices[CIRCLE_MOST_DEVICES];
  uint64_t unreachable = 0u;

  memset(guests, 0, sizeof(guests));
  memset(devices, 0, sizeof(devices));

  while (!g_stop) {
    drops_view v;

    if (!open_view(&v)) {
      if (g_stop) {
        break;
      }

      return fail("The daemon stopped.");
    }

    const pudn_json_node *d = with_text(&v, "drops", "id", id);
    const char *state = d != NULL ? text_of(v.doc, d, "state") : "";
    int open = strcmp(state, "waiting") == 0 || strcmp(state, "calling") == 0;

    if (open && pudn_json_get(v.doc, d, "devices") != NULL) {
      watch_devices(&v, d, devices);

      if (number(v.doc, d, "unreachable") != unreachable) {
        unreachable = number(v.doc, d, "unreachable");
        tell_unreachable(unreachable);
      }

      d = with_text(&v, "drops", "circle", id);
    }

    if (open) {
      attend(a, &v, d, guests);
      forget_unseen(guests, DROP_MOST_GUESTS);
    }

    close_view(&v);

    if (!open) {
      return fail("It was closed.");
    }

    usleep(LOOK_US);
  }

  ignore_interrupt();

  int rc = close_drop(id);

  if (rc == 0) {
    fprintf(stderr, "\nIt is closed.\n");
  }

  return rc;
}

#define MOST_NAMED 5u

/* What a look through the files said about where they were taken */
typedef struct {
  uint32_t cleaned;
  uint32_t unchecked;
} places_seen;

static int32_t see_place(void *user, const char *path, location_finding finding) {
  places_seen *seen = (places_seen *)user;
  const char *slash = strrchr(path, '/');

  seen->cleaned += finding == LOCATION_FOUND;

  if (finding == LOCATION_UNKNOWN && seen->unchecked++ < MOST_NAMED) {
    fputs("  ", stderr);
    print_clean(stderr, slash != NULL ? slash + 1 : path);
    fputs(" may tell where it was taken\n", stderr);
  }

  return PUDN_SDK_OK;
}

/* A daemon from before this was known would send the place without a word */
static int daemon_knows_places(void) {
  char *text = NULL;
  int status = call_daemon("GET", "/status", NULL, &text);
  pudn_json_doc *doc = status == 200 && text != NULL ? pudn_json_parse(text, strlen(text)) : NULL;
  int knows = doc != NULL && number(doc, pudn_json_root(doc), "engine") >= 8u;

  pudn_json_free(doc);
  free(text);

  return knows;
}

/*
 * Photos and films go without the place they were taken at. What cannot be
 * checked goes only with a yes that was typed, as --yes is about people.
 */
int choose_location(const cli_args *a, int32_t *location) {
  *location = PUDN_LOCATION_KEEP;

  if (a->keep_place || a->operand_count == 0) {
    return 0;
  }

  if (!daemon_knows_places()) {
    return fail("The daemon that runs is older than this command. Run pudn stop, then try again.");
  }

  places_seen seen = { 0u, 0u };

  for (int i = 0; i < a->operand_count; ++i) {
    if (sdk_location_survey(a->operands[i], see_place, &seen) != PUDN_SDK_OK) {
      return fail("One of the files cannot be read.");
    }
  }

  if (seen.cleaned > 0u) {
    fprintf(stderr, "The place %u %s taken at is left out. Your own %s it.\n", seen.cleaned, seen.cleaned == 1u ? "file was" : "files were",
            seen.cleaned == 1u ? "file keeps" : "files keep");
  }

  *location = seen.unchecked > 0u ? PUDN_LOCATION_TRY : PUDN_LOCATION_REMOVE;

  if (seen.unchecked == 0u) {
    return 0;
  }

  if (seen.unchecked > MOST_NAMED) {
    fprintf(stderr, "  and %u more\n", seen.unchecked - MOST_NAMED);
  }

  fprintf(stderr, "This could not be checked. Send anyway? [y/N] ");
  fflush(stderr);

  if (typed_yes()) {
    return 0;
  }

  fputc('\n', stderr);

  return fail("Nothing was sent. With --keep-place files go as they are.");
}

/* The files and words of a command as members of a request */
static int put_gifts(const cli_args *a, int32_t location, pudn_buf *body) {
  int ok = 1;

  pudn_buf_text(body, ",\"paths\":[");

  for (int i = 0; i < a->operand_count; ++i) {
    char *path = absolute(a->operands[i]);

    pudn_buf_text(body, i > 0 ? "," : "");
    pudn_buf_json(body, path != NULL ? path : "");
    ok = ok && path != NULL && access(path, R_OK) == 0;
    free(path);
  }

  pudn_buf_printf(body, "],\"location\":\"%s\"", sdk_location_name(location));

  if (a->note != NULL) {
    pudn_buf_text(body, ",\"note\":");
    pudn_buf_json(body, a->note);
  }

  pudn_buf_printf(body, ",\"confirm\":%s,\"remember\":%s", a->confirm ? "true" : "false", a->remember ? "true" : "false");

  return ok;
}

static int tell_code(const cli_args *a, const char *text) {
  char *code = member(text, "code");
  char *link = member(text, "link");
  int ok = code != NULL && link != NULL;

  if (a->json) {
    puts(text);
  } else if (ok) {
    printf("%s\n%s\n", code, link);
  }

  fflush(stdout);
  free(code);
  free(link);

  return ok;
}

/*
 * The id of a contact with this id or name, NULL when there is none. People
 * choose their own names, so two of them may have the same; then *many is set.
 */
static char *find_contact(const char *who, int *many) {
  drops_view v;
  char *id = NULL;

  *many = 0;

  if (open_view(&v)) {
    const pudn_json_node *c = with_text(&v, "contacts", "id", who);

    if (c == NULL) {
      uint32_t same = 0u;

      for (const pudn_json_node *n = first_of(&v, v.root, "contacts"); n != NULL; n = pudn_json_next(v.doc, n)) {
        if (strcmp(text_of(v.doc, n, "name"), who) == 0) {
          c = n;
          ++same;
        }
      }

      *many = same > 1u;
    }

    id = c != NULL && !*many ? sdk_strdup(text_of(v.doc, c, "id")) : NULL;
    close_view(&v);
  }

  return id;
}

typedef struct {
  char *id;
  int is_device;                    /* Of a circle, or else a contact */
  uint32_t same;                    /* How many are meant by these words */
} receiver;

static void match_receivers(const drops_view *v, const pudn_json_node *parent, const char *list, const char *key, const char *who, receiver *out) {
  for (const pudn_json_node *n = first_of(v, parent, list); n != NULL; n = pudn_json_next(v->doc, n)) {
    const char *id = text_of(v->doc, n, "id");
    char shown[SHOWN_NAME_BYTES];
    int fits = strcmp(text_of(v->doc, n, key), who) == 0 ||
               (strcmp(key, "name") == 0 && text_of(v->doc, n, "mark")[0] != '\0' && strcmp(shown_name(v, n, shown), who) == 0);

    if (!fits || (out->id != NULL && strcmp(out->id, id) == 0)) {
      continue; /* A device may be in two circles with us */
    }

    free(out->id);
    out->id = sdk_strdup(id);
    out->is_device = strcmp(list, "devices") == 0;
    out->same++;
  }
}

/*
 * Whom the words after --to mean. A code is a code and an id is an id, whatever
 * others call themselves; a name counts only when nobody else has it, because
 * a device of a circle could take the name of a contact. A name with its mark
 * is only a name too, as anybody could choose to be called that.
 */
static receiver find_receiver(const char *who) {
  static const char *const KEYS[] = { "id", "name" };
  receiver found = { NULL, 0, 0u };
  sdk_invite invite;
  drops_view v;

  if (sdk_invite_read(who, &invite) == PUDN_SDK_OK || !open_view(&v)) {
    return found;
  }

  for (size_t i = 0u; i < 2u && found.same == 0u; ++i) {
    match_receivers(&v, v.root, "contacts", KEYS[i], who, &found);

    for (const pudn_json_node *d = first_of(&v, v.root, "drops"); d != NULL; d = pudn_json_next(v.doc, d)) {
      match_receivers(&v, d, "devices", KEYS[i], who, &found);
    }
  }

  close_view(&v);

  return found;
}

static int refuse_same(const char *who) {
  drops_view v;

  if (open_view(&v)) {
    for (const pudn_json_node *d = first_of(&v, v.root, "drops"); d != NULL; d = pudn_json_next(v.doc, d)) {
      for (const pudn_json_node *n = first_of(&v, d, "devices"); n != NULL; n = pudn_json_next(v.doc, n)) {
        char shown[SHOWN_NAME_BYTES];

        if (strcmp(text_of(v.doc, n, "name"), who) == 0) {
          fprintf(stderr, "%s  ", text_of(v.doc, n, "id"));
          print_clean(stderr, shown_name(&v, n, shown));
          fprintf(stderr, " (%s)\n", text_of(v.doc, n, "device"));
        }
      }
    }

    close_view(&v);
  }

  return fail(SAME_NAME);
}

static char *first_drop(const char *text) {
  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));
  const pudn_json_node *list = doc != NULL ? pudn_json_get(doc, pudn_json_root(doc), "drops") : NULL;
  const pudn_json_node *d = list != NULL ? pudn_json_first(doc, list) : NULL;
  char *id = d != NULL ? sdk_strdup(text_of(doc, d, "id")) : NULL;

  pudn_json_free(doc);

  return id;
}

int cmd_send(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  char *id = NULL;

  if (a->operand_count == 0 && a->note == NULL) {
    return fail("Name a file or a folder, or give some words with --note.");
  }

  int rc = request("GET", "/drops", NULL, &text);

  free(text);
  text = NULL;

  if (rc != 0) {
    return rc;
  }

  int32_t location = PUDN_LOCATION_KEEP;

  rc = choose_location(a, &location);

  if (rc != 0) {
    return rc;
  }

  receiver to = { NULL, 0, 0u };

  if (a->to != NULL) {
    to = find_receiver(a->to);
  }

  if (to.same > 1u) {
    free(to.id);

    return refuse_same(a->to);
  }

  const char *device = to.is_device ? to.id : NULL;
  const char *contact = to.is_device ? NULL : to.id;

  pudn_buf_text(&body, contact != NULL ? "{\"contacts\":[" : device != NULL ? "{\"device\":" : a->to != NULL ? "{\"to\":" : "{\"way\":\"give\"");

  if (a->to != NULL) {
    pudn_buf_json(&body, contact != NULL ? contact : device != NULL ? device : a->to);
    pudn_buf_text(&body, contact != NULL ? "]" : "");
  }

  rc = put_gifts(a, location, &body) ? 0 : fail("One of the files cannot be read.");
  pudn_buf_text(&body, "}");
  rc = rc == 0 && body.failed ? fail("Out of memory.") : rc;
  rc = rc == 0 ? request("POST", contact != NULL ? "/drops/send" : a->to != NULL ? "/drops/call" : "/drops/open", body.data, &text) : rc;

  if (rc == 0) {
    id = contact != NULL ? first_drop(text) : member(text, "id");

    if (a->to == NULL) {
      (void)tell_code(a, text);
    }

    if (contact != NULL) {
      fprintf(stderr, "It is sent as soon as they are there.\n");
    }

    rc = a->detach || id == NULL ? id == NULL : accompany(a, id, 1);
  }

  free(to.id);
  free(id);
  free(text);
  pudn_buf_free(&body);

  return rc;
}

int cmd_receive(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  char *id = NULL;
  int calls = a->operand_count > 0;

  if (a->box && (calls || (a->detach && !a->yes))) {
    return fail(calls ? "A box has a code of its own. Leave out the code." : "Nobody could answer for a box left alone. Add --yes to take everything.");
  }

  char *to = a->to != NULL ? absolute(a->to) : NULL;

  pudn_buf_text(&body, calls ? "{\"to\":" : "{\"way\":\"take\"");

  if (calls) {
    pudn_buf_json(&body, a->operands[0]);
  }

  if (a->box) {
    pudn_buf_printf(&body, ",\"uses\":0,\"lifetime\":0,\"takeAll\":%s", a->yes ? "true" : "false");
  }

  if (to != NULL) {
    pudn_buf_text(&body, ",\"downloadDir\":");
    pudn_buf_json(&body, to);
  }

  pudn_buf_printf(&body, ",\"remember\":%s}", a->remember ? "true" : "false");

  if (a->box && !a->detach) {
    heed_interrupt(); /* From before it is open, so that it is always closed */
  }

  int rc = body.failed ? fail("Out of memory.") : request("POST", calls ? "/drops/call" : "/drops/open", body.data, &text);

  if (rc == 0) {
    id = member(text, "id");

    if (!calls) {
      (void)tell_code(a, text);
    }

    rc = id == NULL ? 1 : a->detach ? 0 : a->box ? keep_open(a, id) : accompany(a, id, 0);
  }

  free(to);
  free(id);
  free(text);
  pudn_buf_free(&body);

  return rc;
}

/* Open a circle, or join the one of a code or link, and stay in it */
int cmd_circle(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  int joins = a->operand_count > 0;

  if (a->detach && !a->yes) {
    return fail("Nobody could answer for a circle left alone. Add --yes to take everything.");
  }

  char *to = a->to != NULL ? absolute(a->to) : NULL;

  pudn_buf_printf(&body, "{\"way\":\"meet\",\"takeAll\":%s", a->yes ? "true" : "false");

  if (joins) {
    pudn_buf_text(&body, ",\"to\":");
    pudn_buf_json(&body, a->operands[0]);
  }

  if (to != NULL) {
    pudn_buf_text(&body, ",\"downloadDir\":");
    pudn_buf_json(&body, to);
  }

  pudn_buf_text(&body, "}");

  if (!a->detach) {
    heed_interrupt();
  }

  int rc = body.failed ? fail("Out of memory.") : request("POST", joins ? "/drops/call" : "/drops/open", body.data, &text);
  char *id = rc == 0 ? member(text, "id") : NULL;

  if (rc == 0) {
    (void)tell_code(a, text);
    rc = id == NULL ? 1 : a->detach ? 0 : keep_open(a, id);
  }

  free(to);
  free(id);
  free(text);
  pudn_buf_free(&body);

  return rc;
}

/* A drop by its id, or by its code however it is written */
static const pudn_json_node *find_drop(const drops_view *v, const char *who) {
  const pudn_json_node *d = with_text(v, "drops", "id", who);
  sdk_invite invite;
  char shown[SDK_CODE_BYTES + 8u];

  if (d != NULL || sdk_invite_read(who, &invite) != PUDN_SDK_OK) {
    return d;
  }

  sdk_invite_show(invite.code, shown);

  return with_text(v, "drops", "code", shown);
}

int cmd_drops(const cli_args *a) {
  drops_view v;
  char *text = NULL;
  int rc = request("GET", "/drops", NULL, &text);

  if (rc == 0 && a->json) {
    puts(text);
  }

  free(text);

  if (rc != 0 || a->json) {
    return rc;
  }

  if ((a->close || a->remove != NULL) && a->operand_count == 0) {
    return fail("Name the one to close, by its id or its code.");
  }

  if (!open_view(&v)) {
    return fail("The daemon stopped.");
  }

  if (a->operand_count > 0) {
    const pudn_json_node *d = find_drop(&v, a->operands[0]);

    rc = d == NULL ? fail("There is nothing with this id or code.") : 0;

    if (rc == 0 && a->close) {
      rc = close_drop(text_of(v.doc, d, "id"));
    } else if (rc == 0 && a->remove != NULL) {
      pudn_buf body = { NULL, 0u, 0u, 0 };
      char *told = NULL;

      pudn_buf_text(&body, "{\"drop\":");
      pudn_buf_json(&body, text_of(v.doc, d, "id"));
      pudn_buf_text(&body, ",\"device\":");
      pudn_buf_json(&body, a->remove);
      pudn_buf_text(&body, "}");
      rc = body.failed ? fail("Out of memory.") : request("POST", "/drops/remove", body.data, &told);
      free(body.data);
      free(told);
    } else if (rc == 0) {
      printf("%s\n%s\n", text_of(v.doc, d, "code"), text_of(v.doc, d, "link"));
    }
  }

  for (const pudn_json_node *d = a->operand_count == 0 ? first_of(&v, v.root, "drops") : NULL; d != NULL; d = pudn_json_next(v.doc, d)) {
    printf("%s  %-4s  %-8s  %s\n", text_of(v.doc, d, "id"), text_of(v.doc, d, "way"), text_of(v.doc, d, "state"), text_of(v.doc, d, "code"));
  }

  close_view(&v);

  return rc;
}

static int change_contact(const cli_args *a, const char *id) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;

  pudn_buf_printf(&body, "{\"contact\":\"%s\"", id);

  if (a->name != NULL) {
    pudn_buf_text(&body, ",\"name\":");
    pudn_buf_json(&body, a->name);
  }

  if (a->trust || a->ask) {
    pudn_buf_printf(&body, ",\"trusted\":%s", a->trust ? "true" : "false");
  }

  pudn_buf_text(&body, "}");

  int rc = body.failed ? fail("Out of memory.") : request("POST", a->forget ? "/drops/forget" : "/drops/contact", body.data, &text);

  free(text);
  pudn_buf_free(&body);

  return rc;
}

int cmd_contacts(const cli_args *a) {
  drops_view v;
  char *text = NULL;
  int rc = request("GET", "/drops", NULL, &text);

  free(text);

  if (rc != 0) {
    return rc;
  }

  if (a->operand_count > 0) {
    int many = 0;
    char *id = find_contact(a->operands[0], &many);

    rc = id != NULL ? change_contact(a, id) : fail(many ? SAME_NAME : "There is no such contact.");
    free(id);

    return rc;
  }

  if (!open_view(&v)) {
    return fail("The daemon stopped.");
  }

  for (const pudn_json_node *c = first_of(&v, v.root, "contacts"); c != NULL; c = pudn_json_next(v.doc, c)) {
    printf("%s  %-8s ", text_of(v.doc, c, "id"), pudn_json_bool(v.doc, c, "trusted", 0) ? "trusted" : "ask");
    print_clean(stdout, or_somebody(text_of(v.doc, c, "name")));
    putchar('\n');
  }

  close_view(&v);

  return 0;
}

int cmd_name(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;

  pudn_buf_text(&body, "{\"name\":");
  pudn_buf_json(&body, a->operands[0]);
  pudn_buf_text(&body, "}");

  int rc = body.failed ? fail("Out of memory.") : request("POST", "/drops/name", body.data, &text);

  free(text);
  pudn_buf_free(&body);

  return rc;
}
