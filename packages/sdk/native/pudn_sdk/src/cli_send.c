/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Commands that send to people and receive from them.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cli.h"
#include "drop.h"

#define LOOK_US 250000

static const char SAME_NAME[] = "Several contacts have this name. Use the id that pudn contacts shows.";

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
  const pudn_json_node *list = pudn_json_get(v->doc, node, key);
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

/* Show what is offered or who came, and take a yes or a no */
static int decide(const cli_args *a, const drops_view *v, const pudn_json_node *guest, int gives) {
  char size[24];
  char line[16] = "";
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
  return fgets(line, sizeof(line), stdin) != NULL && (line[0] == 'y' || line[0] == 'Y');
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

/* Let an interrupt also end the wait for an answer that is being typed */
static void heed_interrupt(void) {
  struct sigaction act;
  memset(&act, 0, sizeof(act));
  act.sa_handler = on_signal;
  (void)sigemptyset(&act.sa_mask);
  (void)sigaction(SIGINT, &act, NULL);
  (void)sigaction(SIGTERM, &act, NULL);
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

/* One who came to the box, and what was told about them already */
typedef struct {
  char id[24];
  int checked;
  int ended;
} box_guest;

static box_guest *known_guest(box_guest known[DROP_MOST_GUESTS], const drops_view *v, const pudn_json_node *drop, const char *id) {
  box_guest *room = NULL;
  for (uint32_t i = 0u; i < DROP_MOST_GUESTS; ++i) {
    const pudn_json_node *n = first_of(v, drop, "guests");
    if (strcmp(known[i].id, id) == 0) {
      return &known[i];
    }
    while (n != NULL && strcmp(text_of(v->doc, n, "id"), known[i].id) != 0) {
      n = pudn_json_next(v->doc, n);
    }
    room = n == NULL ? &known[i] : room;
  }
  if (room != NULL) {
    memset(room, 0, sizeof(*room));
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

/* Ask about one guest and tell what came of it, each thing once */
static void attend_guest(const cli_args *a, const drops_view *v, const pudn_json_node *guest, box_guest *known) {
  const char *state = text_of(v->doc, guest, "state");
  if (!known->checked && text_of(v->doc, guest, "check")[0] != '\0') {
    known->checked = 1;
    show_check(v, guest);
  }
  if (strcmp(state, "asking") == 0) {
    settle(a, v, guest, 0);
  } else if (!known->ended && strcmp(state, "delivered") == 0) {
    known->ended = 1;
    tell_arrival(v, guest);
  } else if (!known->ended && strcmp(state, "failed") == 0) {
    known->ended = 1;
    tell_failure(v, guest);
  }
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

/* Stay with a box, take from everybody who comes, and close it at the end */
static int keep_box(const cli_args *a, const char *id) {
  box_guest known[DROP_MOST_GUESTS];
  memset(known, 0, sizeof(known));
  heed_interrupt();
  while (!g_stop) {
    drops_view v;
    if (!open_view(&v)) {
      return fail("The daemon stopped.");
    }
    const pudn_json_node *d = with_text(&v, "drops", "id", id);
    int open = d != NULL && strcmp(text_of(v.doc, d, "state"), "waiting") == 0;
    for (const pudn_json_node *n = open ? first_of(&v, d, "guests") : NULL; n != NULL && !g_stop; n = pudn_json_next(v.doc, n)) {
      box_guest *one = known_guest(known, &v, d, text_of(v.doc, n, "id"));
      if (one != NULL) {
        attend_guest(a, &v, n, one);
      }
    }
    close_view(&v);
    if (!open) {
      return fail("The box was closed.");
    }
    usleep(LOOK_US);
  }
  fprintf(stderr, "\nThe box is closed.\n");
  return close_drop(id);
}

/* The files and words of a command as members of a request */
static int put_gifts(const cli_args *a, pudn_buf *body) {
  int ok = 1;
  pudn_buf_text(body, ",\"paths\":[");
  for (int i = 0; i < a->operand_count; ++i) {
    char *path = absolute(a->operands[i]);
    pudn_buf_text(body, i > 0 ? "," : "");
    pudn_buf_json(body, path != NULL ? path : "");
    ok = ok && path != NULL && access(path, R_OK) == 0;
    free(path);
  }
  pudn_buf_text(body, "]");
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
  int many = 0;
  char *contact = a->to != NULL ? find_contact(a->to, &many) : NULL;
  if (many) {
    return fail(SAME_NAME);
  }
  pudn_buf_text(&body, contact != NULL ? "{\"contacts\":[" : a->to != NULL ? "{\"to\":" : "{\"way\":\"give\"");
  if (a->to != NULL) {
    pudn_buf_json(&body, contact != NULL ? contact : a->to);
    pudn_buf_text(&body, contact != NULL ? "]" : "");
  }
  rc = put_gifts(a, &body) ? 0 : fail("One of the files cannot be read.");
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
  free(contact);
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
  int rc = body.failed ? fail("Out of memory.") : request("POST", calls ? "/drops/call" : "/drops/open", body.data, &text);
  if (rc == 0) {
    id = member(text, "id");
    if (!calls) {
      (void)tell_code(a, text);
    }
    rc = id == NULL ? 1 : a->detach ? 0 : a->box ? keep_box(a, id) : accompany(a, id, 0);
  }
  free(to);
  free(id);
  free(text);
  pudn_buf_free(&body);
  return rc;
}

/* A drop by its id, or by its code as it was shown */
static const pudn_json_node *find_drop(const drops_view *v, const char *who) {
  const pudn_json_node *d = with_text(v, "drops", "id", who);
  return d != NULL ? d : with_text(v, "drops", "code", who);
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
  if (a->close && a->operand_count == 0) {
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
