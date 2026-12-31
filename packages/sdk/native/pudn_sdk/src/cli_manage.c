/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The commands that decide how objects are treated and in what order they
 * download. Each writes one request, which the daemon carries out.
 */
#include <stdlib.h>
#include <string.h>
#include "cli.h"

typedef struct {
  const char *name;
  const char *value;
} cli_word;

typedef struct {
  const char *name;
  const char *digits;
} cli_count;

/* Begins a member, after a comma when there is one before it */
static void put_name(pudn_buf *body, const char *name) {
  pudn_buf_printf(body, "%s\"%s\":", body->len > 1u ? "," : "", name);
}

static void put_word(pudn_buf *body, const char *name, const char *value) {
  put_name(body, name);
  pudn_buf_json(body, value);
}

static void put_count(pudn_buf *body, const cli_count *count) {
  if (count->digits == NULL) {
    return;
  }

  size_t len = strlen(count->digits);

  if (len == 0u || strspn(count->digits, "0123456789") != len) {
    body->failed = 1;

    return;
  }

  put_name(body, count->name);
  pudn_buf_printf(body, "%llu", strtoull(count->digits, NULL, 10));
}

static int decide(const cli_args *a, const char *action, const cli_word *word, const cli_count counts[2]) {
  char path[64];
  char *text = NULL;
  pudn_buf body = { NULL, 0u, 0u, 0 };

  pudn_buf_text(&body, "{");

  if (a->operand_count > 0) {
    put_word(&body, "object", a->operands[0]);
  }

  if (word != NULL) {
    put_word(&body, word->name, word->value);
  }

  for (size_t i = 0u; counts != NULL && i < 2u; ++i) {
    put_count(&body, &counts[i]);
  }

  if (a->usual) {
    put_name(&body, "usual");
    pudn_buf_text(&body, "true");
  }

  if (a->files != NULL) {
    put_name(&body, "files");
    pudn_buf_printf(&body, "[%s]", a->files);
  }

  pudn_buf_text(&body, "}");
  snprintf(path, sizeof(path), "/manage/%s", action);

  int rc = body.failed ? fail("A number is expected there.") : request("POST", path, body.data, &text);

  if (rc == 0 && a->json) {
    rc = print_member(a, text, "id");
  }

  pudn_buf_free(&body);
  free(text);

  return rc;
}

int cmd_limit(const cli_args *a) {
  const cli_count speeds[2] = { { "download", a->down }, { "upload", a->up } };
  char body[128];
  char *text = NULL;

  if (a->operand_count > 0) {
    return decide(a, "limits", NULL, speeds);
  }

  snprintf(body, sizeof(body), "{\"download\":%llu,\"upload\":%llu}", a->down != NULL ? strtoull(a->down, NULL, 10) : 0ull,
           a->up != NULL ? strtoull(a->up, NULL, 10) : 0ull);

  int rc = request("POST", "/limits", body, &text);

  free(text);

  return rc;
}

int cmd_goal(const cli_args *a) {
  const cli_count goal[2] = { { "ratio", a->ratio }, { "seconds", a->seconds } };

  return decide(a, "goal", NULL, goal);
}

int cmd_queue(const cli_args *a) {
  const cli_count line[2] = { { "most", a->most }, { "patience", a->patience } };

  return a->operand_count > 0 ? fail("The queue takes no object. See: pudn turn") : decide(a, "queue", NULL, line);
}

int cmd_check(const cli_args *a) { return decide(a, "check", NULL, NULL); }

int cmd_start(const cli_args *a) { return decide(a, "hurry", NULL, NULL); }

int cmd_label(const cli_args *a) {
  const cli_word label = { "label", a->name != NULL ? a->name : "" };

  return decide(a, "label", &label, NULL);
}

int cmd_turn(const cli_args *a) {
  const cli_word place = { "to", a->to };

  return a->to != NULL ? decide(a, "turn", &place, NULL) : fail("Say where: --to first, earlier, later or last.");
}

int cmd_move(const cli_args *a) {
  char *folder = a->to != NULL ? absolute(a->to) : NULL;
  const cli_word place = { "folder", folder };
  int rc = folder != NULL ? decide(a, "move", &place, NULL) : fail("Say where: --to FOLDER.");

  free(folder);

  return rc;
}

int cmd_priority(const cli_args *a) {
  const cli_word priority = { "priority", a->to };

  if (a->to == NULL) {
    return fail("Say which: --to skip, low, normal or high.");
  }

  if (a->files != NULL && strspn(a->files, "0123456789,") != strlen(a->files)) {
    return fail("Files are numbers with commas between them, as in 0,2.");
  }

  return decide(a, "rank", &priority, NULL);
}
