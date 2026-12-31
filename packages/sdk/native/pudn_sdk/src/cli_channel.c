/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The commands about channels: publish on one of ours, follow one of somebody
 * else, and look after both.
 */
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "cli.h"

#define LOOK_US 250000
#define KEY_SHOWN 12
#define SECRET_BYTES 80

typedef struct {
  char *text;
  pudn_json_doc *doc;
} channels_view;

typedef struct {
  char key[65];
  int found;
  int owns;
  char state[16];
} chosen;

static void close_view(channels_view *v) {
  pudn_json_free(v->doc);
  free(v->text);
}

static const pudn_json_node *open_view(channels_view *v) {
  memset(v, 0, sizeof(*v));

  if (request("GET", "/channels", NULL, &v->text) != 0) {
    return NULL;
  }

  v->doc = v->text != NULL ? pudn_json_parse(v->text, strlen(v->text)) : NULL;

  const pudn_json_node *list = v->doc != NULL ? pudn_json_get(v->doc, pudn_json_root(v->doc), "channels") : NULL;

  return list != NULL ? pudn_json_first(v->doc, list) : NULL;
}

static void copy(char *out, size_t cap, const char *text) { snprintf(out, cap, "%s", text != NULL ? text : ""); }

/* By its key, the first digits of it, or its name. Names are not unique, so found counts them. */
static chosen choose(const char *who, int ours_only) {
  channels_view v;
  chosen out;
  size_t len = strlen(who);

  memset(&out, 0, sizeof(out));

  for (const pudn_json_node *c = open_view(&v); c != NULL; c = pudn_json_next(v.doc, c)) {
    const char *key = text_of(v.doc, c, "key");
    int owns = pudn_json_bool(v.doc, c, "own", 0);

    if ((owns || !ours_only) && ((len >= 6u && strncmp(key, who, len) == 0) || strcmp(text_of(v.doc, c, "name"), who) == 0)) {
      out.found++;
      out.owns = owns;
      copy(out.key, sizeof(out.key), key);
      copy(out.state, sizeof(out.state), text_of(v.doc, c, "state"));
    }
  }

  close_view(&v);

  return out;
}

static int ask(const char *action, const pudn_buf *body, char **out) {
  char path[48];

  snprintf(path, sizeof(path), "/channels/%s", action);

  return body->failed ? fail("Out of memory.") : request("POST", path, body->data, out);
}

/* Until the channel says so, since the files are read first. Returns the command's exit code. */
static int wait_published(const cli_args *a, const char *key, const char *before) {
  while (!g_stop) {
    channels_view v;
    int end = -1;
    const pudn_json_node *c = open_view(&v);

    while (c != NULL && strcmp(text_of(v.doc, c, "key"), key) != 0) {
      c = pudn_json_next(v.doc, c);
    }

    char heard[24];

    snprintf(heard, sizeof(heard), "%llu", c != NULL ? (unsigned long long)number(v.doc, c, "number") : 0ull);

    if (c == NULL) {
      end = fail("The channel is gone.");
    } else if (text_of(v.doc, c, "error")[0] != '\0') {
      end = fail(text_of(v.doc, c, "error"));
    } else if (text_of(v.doc, c, "pending")[0] == '\0' && strcmp(heard, before) != 0) {
      puts(a->json ? v.text : text_of(v.doc, c, "link"));
      end = 0;
    }

    close_view(&v);

    if (end >= 0) {
      return end;
    }

    usleep(LOOK_US);
  }

  return 1;
}

static void number_now(const char *key, char out[24]) {
  channels_view v;

  snprintf(out, 24u, "0");

  for (const pudn_json_node *c = open_view(&v); c != NULL; c = pudn_json_next(v.doc, c)) {
    if (strcmp(text_of(v.doc, c, "key"), key) == 0) {
      snprintf(out, 24u, "%llu", (unsigned long long)number(v.doc, c, "number"));
    }
  }

  close_view(&v);
}

int cmd_publish(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  char before[24] = "0";
  int32_t location = PUDN_LOCATION_KEEP;

  if (a->operand_count != 1 || a->name == NULL || a->name[0] == '\0') {
    return fail("Name one file or folder, and the channel with --name.");
  }

  chosen one = choose(a->name, 1);

  if (one.found > 1) {
    return fail("Several channels have this name. Use the key that pudn channels shows.");
  }

  int rc = choose_location(a, &location);

  if (rc != 0) {
    return rc;
  }

  char *path = absolute(a->operands[0]);

  if (path == NULL || access(path, R_OK) != 0) {
    free(path);

    return fail("This file cannot be read.");
  }

  pudn_buf_text(&body, "{\"path\":");
  pudn_buf_json(&body, path);
  pudn_buf_printf(&body, ",\"location\":\"%s\",\"", sdk_location_name(location));
  pudn_buf_text(&body, one.found ? "channel\":" : "name\":");
  pudn_buf_json(&body, one.found ? one.key : a->name);
  pudn_buf_text(&body, "}");
  free(path);

  if (one.found) {
    number_now(one.key, before);
  }

  rc = ask(one.found ? "publish" : "open", &body, &text);
  pudn_buf_free(&body);

  char *key = rc == 0 ? member(text, "key") : NULL;

  free(text);

  if (key != NULL) {
    signal(SIGINT, on_signal);
    rc = wait_published(a, key, before);
  }

  free(key);

  return rc;
}

int cmd_follow(const cli_args *a) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  char *folder = a->to != NULL ? absolute(a->to) : NULL;

  pudn_buf_text(&body, "{\"link\":");
  pudn_buf_json(&body, a->operands[0]);
  pudn_buf_printf(&body, ",\"get\":%s", a->ask ? "false" : "true");

  if (folder != NULL) {
    pudn_buf_text(&body, ",\"downloadDir\":");
    pudn_buf_json(&body, folder);
  }

  pudn_buf_text(&body, "}");
  free(folder);

  int rc = ask("follow", &body, &text);

  pudn_buf_free(&body);

  if (rc == 0 && a->json) {
    puts(text);
  } else if (rc == 0) {
    puts(a->ask ? "Followed. pudn channels shows what is new." : "Followed. What is new is taken while the daemon runs.");
  }

  free(text);

  return rc;
}

static int restore_key(void) {
  char line[SECRET_BYTES];
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;

  if (isatty(STDIN_FILENO)) {
    fputs("Key: ", stderr);
  }

  if (fgets(line, sizeof(line), stdin) == NULL) {
    return fail("No key came.");
  }

  line[strcspn(line, " \t\r\n")] = '\0';
  pudn_buf_text(&body, "{\"secret\":");
  pudn_buf_json(&body, line);
  pudn_buf_text(&body, "}");

  int rc = ask("open", &body, &text);

  memset(line, 0, sizeof(line));
  pudn_buf_free(&body);

  char *link = rc == 0 ? member(text, "link") : NULL;

  if (link != NULL) {
    puts(link);
  }

  free(link);
  free(text);

  return rc;
}

/* What a flag of the command asks for */
typedef struct {
  size_t flag;
  const char *action;
  const char *shows;                /* The member of the answer to print */
  const char *warning;              /* Said unless --yes is there, and then nothing is done */
} channel_task;

static const channel_task TASKS[] = {
  { offsetof(cli_args, withdraw), "withdraw", NULL, NULL },
  { offsetof(cli_args, end), "end", NULL, "An ended channel can never be used again. Add --yes to end it." },
  { offsetof(cli_args, secret), "secret", "secret", NULL },
  { offsetof(cli_args, fetch), "fetch", NULL, NULL },
  { offsetof(cli_args, forget), "forget", NULL, NULL }
};

static int run_task(const cli_args *a, const channel_task *task, const chosen *one) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  char *text = NULL;
  int loses = strcmp(task->action, "forget") == 0 && one->owns && strcmp(one->state, "ended") != 0;
  const char *warning = loses ? "This also deletes its key, and then nobody can ever publish on it or end it. Keep the key with --secret, or add --yes." : task->warning;

  if (warning != NULL && !a->yes) {
    return fail(warning);
  }

  pudn_buf_printf(&body, "{\"channel\":\"%s\"%s}", one->key, loses ? ",\"loseKey\":true" : "");

  int rc = ask(task->action, &body, &text);

  pudn_buf_free(&body);

  if (rc == 0 && task->shows != NULL) {
    rc = print_member(a, text, task->shows);
  }

  free(text);

  return rc;
}

static void print_age(uint64_t checked) {
  static const struct { uint64_t seconds; const char *unit; } UNITS[] = { { 86400u, "days" }, { 3600u, "hours" }, { 60u, "minutes" }, { 1u, "seconds" } };
  uint64_t now = (uint64_t)time(NULL);
  uint64_t age = now > checked ? now - checked : 0u;

  if (checked == 0u) {
    fputs("  never confirmed", stdout);

    return;
  }

  for (size_t i = 0u; i < sizeof(UNITS) / sizeof(UNITS[0]); ++i) {
    if (age >= 2u * UNITS[i].seconds || UNITS[i].seconds == 1u) {
      printf("  confirmed %llu %s ago", (unsigned long long)(age / UNITS[i].seconds), UNITS[i].unit);

      return;
    }
  }
}

static void print_channel(const pudn_json_doc *doc, const pudn_json_node *c) {
  int owns = pudn_json_bool(doc, c, "own", 0);

  printf("%.*s  %-7s  %-9s  ", KEY_SHOWN, text_of(doc, c, "key"), owns ? "ours" : "follows", text_of(doc, c, "state"));
  print_clean(stdout, text_of(doc, c, "name"));

  if (text_of(doc, c, "title")[0] != '\0') {
    fputs(": ", stdout);
    print_clean(stdout, text_of(doc, c, "title"));
  }

  if (!owns) {
    print_age(number(doc, c, "checked"));
  }

  if (pudn_json_bool(doc, c, "conflict", 0)) {
    fputs("  its owner said two things at once", stdout);
  }

  if (text_of(doc, c, "error")[0] != '\0') {
    printf("  %s", text_of(doc, c, "error"));
  }

  putchar('\n');
}

int cmd_channels(const cli_args *a) {
  channels_view v;
  const channel_task *task = NULL;

  for (size_t i = 0u; i < sizeof(TASKS) / sizeof(TASKS[0]); ++i) {
    task = *(const int *)((const char *)a + TASKS[i].flag) ? &TASKS[i] : task;
  }

  if (a->restore) {
    return restore_key();
  }

  if (task != NULL && a->operand_count != 1) {
    return fail("Name one channel, by its name or its key.");
  }

  if (a->operand_count == 1) {
    chosen one = choose(a->operands[0], 0);

    if (one.found != 1) {
      return fail(one.found == 0 ? "There is no such channel." : "Several channels are called this. Use the key that pudn channels shows.");
    }

    if (task != NULL) {
      return run_task(a, task, &one);
    }

    const pudn_json_node *c = open_view(&v);

    while (c != NULL && strcmp(text_of(v.doc, c, "key"), one.key) != 0) {
      c = pudn_json_next(v.doc, c);
    }

    if (c != NULL) {
      print_channel(v.doc, c);
      puts(text_of(v.doc, c, "link"));
    }

    close_view(&v);

    return 0;
  }

  const pudn_json_node *c = open_view(&v);
  int rc = v.doc != NULL ? 0 : 1;

  if (rc == 0 && a->json) {
    puts(v.text);
    c = NULL;
  }

  for (; c != NULL; c = pudn_json_next(v.doc, c)) {
    print_channel(v.doc, c);
  }

  close_view(&v);

  return rc;
}
