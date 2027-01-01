/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Adapters: from a document to a command.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "digest.h"
#include "real.h"

#define WORDS_MOST 48u
#define ENV_MOST 24u

const char *const COMMAND_NAMES[] = { "daemon", "share", "fetch", "relay", "directory", "box", "circle", "publish", "withdraw", "end", "stop", NULL };

/* A program without a folder in its name is looked for where the shell would look */
static int find_program(const char *folder, const char *program, char out[LAB_PATH_BYTES]) {
  char path[LAB_PATH_BYTES];
  char real[LAB_PATH_BYTES];

  if (strchr(program, '/') != NULL) {
    if (program[0] == '/') {
      (void)lab_format(path, sizeof(path), "%s", program);
    } else {
      lab_join(path, folder, program);
    }

    return lab_real_path(path, real) == 0 && access(real, X_OK) == 0 && lab_format(out, LAB_PATH_BYTES, "%s", real) ? 0 : -1;
  }

  const char *all = getenv("PATH");

  while (all != NULL && *all != '\0') {
    const char *end = strchr(all, ':');
    int len = (int)(end != NULL ? end - all : (long)strlen(all));

    if (all[0] == '/' && lab_format(out, LAB_PATH_BYTES, "%.*s/%s", len, all, program) && access(out, X_OK) == 0) {
      return 0;
    }

    all = end != NULL ? end + 1 : NULL;
  }

  return -1;
}

lab_adapter *adapter_load(const real_options *options, const char *name, char why[256]) {
  char leaf[LAB_NAME_BYTES + 8u];
  char path[LAB_PATH_BYTES];
  char reason[160] = "";

  if (strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(name) || name[0] == '\0') {
    (void)lab_format(why, 256u, "an adapter cannot be called %s", name);

    return NULL;
  }

  (void)lab_format(leaf, sizeof(leaf), "%s.json", name);
  lab_join(path, options->adapters, leaf);

  json *document = json_load(path, reason);

  if (document == NULL || document->kind != JSON_OBJECT) {
    json_free(document);
    (void)lab_format(why, 256u, "there is no usable adapter %s: %s", name, reason);

    return NULL;
  }

  lab_adapter *a = (lab_adapter *)lab_alloc(1u, sizeof(*a));

  a->document = document;
  (void)lab_format(a->name, sizeof(a->name), "%s", name);
  (void)lab_format(a->folder, sizeof(a->folder), "%s", options->adapters);

  const char *program = json_str(document, "program", "");

  for (uint32_t i = 0u; i < options->override_count; ++i) {
    size_t len = strlen(name);

    if (strncmp(options->overrides[i], name, len) == 0 && options->overrides[i][len] == '=') {
      program = options->overrides[i] + len + 1u;
    }
  }

  if (find_program(a->folder, program, a->program) != 0) {
    (void)lab_format(why, 256u, "the program of %s is not there: %s", name, program);
    adapter_free(a);

    return NULL;
  }

  return a;
}

void adapter_free(lab_adapter *a) {
  if (a != NULL) {
    json_free(a->document);
    lab_free(a);
  }
}

int adapter_can(const lab_adapter *a, command_kind kind) { return json_get(a->document, COMMAND_NAMES[kind]) != NULL; }

const char *adapter_ready(const lab_adapter *a, command_kind kind) { return json_str(json_get(a->document, COMMAND_NAMES[kind]), "ready", ""); }

int adapter_stays(const lab_adapter *a, command_kind kind) {
  const json *stays = json_get(json_get(a->document, COMMAND_NAMES[kind]), "stays");

  return stays != NULL && stays->yes;
}

const char *adapter_beyond(const lab_adapter *a, const char *attack) { return json_str(json_get(a->document, "beyond"), attack, NULL); }

/* A word that names a file after {adapters} is filled, and that is not the program itself */
static int named_file(const lab_adapter *a, const char *word, char out[LAB_PATH_BYTES]) {
  lab_text filled = { NULL, 0u, 0u };

  lab_puts(&filled, "");

  for (const char *c = word; *c != '\0'; ++c) {
    const char *end = *c == '{' ? strchr(c, '}') : NULL;
    char name[32];

    if (end != NULL && lab_format(name, sizeof(name), "%.*s", (int)(end - c - 1), c + 1) && strcmp(name, "adapters") == 0) {
      lab_puts(&filled, a->folder);
      c = end;
    } else if (end != NULL) {
      lab_text_free(&filled);

      return 0;
    } else {
      lab_put(&filled, c, 1u);
    }
  }

  int found = filled.data != NULL && strchr(filled.data, '/') != NULL && lab_exists(filled.data) &&
              lab_real_path(filled.data, out) == 0 && strcmp(out, a->program) != 0;

  lab_text_free(&filled);

  return found;
}

static int script_in(const lab_adapter *a, const json *list, char path[LAB_PATH_BYTES]) {
  for (const json *w = list != NULL ? list->first : NULL; w != NULL; w = w->next) {
    if (w->text != NULL && named_file(a, w->text, path)) {
      return 1;
    }
  }

  return 0;
}

void adapter_script(const lab_adapter *a, char out[65]) {
  char path[LAB_PATH_BYTES];

  (void)lab_format(out, 65u, "none");

  for (uint32_t i = 0u; i < COMMAND_COUNT; ++i) {
    const json *command = json_get(a->document, COMMAND_NAMES[i]);
    const json *options = json_get(command, "options");

    if (script_in(a, json_get(command, "args"), path)) {
      (void)sha256_file(path, out);

      return;
    }

    for (const json *o = options != NULL ? options->first : NULL; o != NULL; o = o->next) {
      if (script_in(a, o, path)) {
        (void)sha256_file(path, out);

        return;
      }
    }
  }
}

static void value_of(const lab_adapter *a, const adapter_values *v, const char *name, lab_text *out) {
  const struct { const char *name; const char *text; uint64_t number; } VALUES[] = {
    { "folder", v->folder, 0u }, { "output", v->output, 0u }, { "input", v->input, 0u }, { "name", v->name, 0u }, { "descriptor", v->descriptor, 0u },
    { "link", v->link, 0u }, { "relay", v->relay, 0u }, { "directory", v->directory, 0u }, { "adapters", a->folder, 0u }, { "port", NULL, v->port },
    { "block", NULL, v->block }, { "upload", NULL, v->upload }, { "download", NULL, v->download }
  };

  for (uint32_t i = 0u; i < LAB_COUNT(VALUES); ++i) {
    if (strcmp(VALUES[i].name, name) == 0) {
      if (VALUES[i].text != NULL) {
        lab_puts(out, VALUES[i].text);
      } else if (VALUES[i].number > 0u || strcmp(name, "port") == 0) {
        lab_printf(out, "%llu", (unsigned long long)VALUES[i].number);
      }

      return;
    }
  }

  lab_die("the adapter %s uses {%s}, which has no meaning", a->name, name);
}

/* Each word stays one argument whatever its value holds: no shell ever sees it */
static char *fill(const lab_adapter *a, const adapter_values *v, const char *word) {
  lab_text out = { NULL, 0u, 0u };

  lab_puts(&out, "");

  for (const char *c = word; *c != '\0'; ++c) {
    const char *end = *c == '{' ? strchr(c, '}') : NULL;
    char name[32];

    if (end != NULL && lab_format(name, sizeof(name), "%.*s", (int)(end - c - 1), c + 1)) {
      value_of(a, v, name, &out);
      c = end;
    } else {
      lab_put(&out, c, 1u);
    }
  }

  return out.data;
}

static uint32_t add_words(const lab_adapter *a, const adapter_values *v, const json *list, char **words, uint32_t count) {
  for (const json *w = list != NULL ? list->first : NULL; w != NULL; w = w->next) {
    if (count + 1u >= WORDS_MOST || w->text == NULL) {
      lab_die("a command of the adapter %s is too long or holds more than text", a->name);
    }

    words[count++] = fill(a, v, w->text);
  }

  return count;
}

static int option_applies(const adapter_values *v, const char *name) {
  return (strcmp(name, "alone") == 0 && v->directory == NULL) || (strcmp(name, "relay") == 0 && v->relay != NULL) ||
         (strcmp(name, "directory") == 0 && v->directory != NULL) || (strcmp(name, "upload") == 0 && v->upload > 0u) ||
         (strcmp(name, "download") == 0 && v->download > 0u);
}

lab_process *adapter_start(const lab_adapter *a, command_kind kind, const adapter_values *v, const process_limits *limits, int isolated, const char *log, char why[256]) {
  char *words[WORDS_MOST] = { NULL };
  char *env[ENV_MOST] = { NULL };
  char name[LAB_NAME_BYTES * 2u];
  const json *command = json_get(a->document, COMMAND_NAMES[kind]);
  const json *options = json_get(command, "options");
  const json *more = json_get(a->document, "env");
  uint32_t count = 0u;
  uint32_t vars = 0u;

  if (command == NULL) {
    (void)lab_format(why, 256u, "the adapter %s has no %s command", a->name, COMMAND_NAMES[kind]);

    return NULL;
  }

  words[count++] = lab_copy(a->program);
  count = add_words(a, v, json_get(command, "args"), words, count);

  for (const json *o = options != NULL ? options->first : NULL; o != NULL; o = o->next) {
    if (option_applies(v, o->key)) {
      count = add_words(a, v, o, words, count);
    }
  }

  /* The environment of a program holds what the adapter gives and nothing of the caller's */
  static const char *const USUAL[] = { "PATH=/usr/bin:/bin", "HOME={folder}", "TMPDIR={folder}", "LC_ALL=C" };

  for (uint32_t i = 0u; i < LAB_COUNT(USUAL); ++i) {
    env[vars++] = fill(a, v, USUAL[i]);
  }

  const json *here = v->outside ? NULL : json_get(a->document, "localEnv");

  for (const json *e = more != NULL && more->first != NULL ? more->first : here != NULL ? here->first : NULL; e != NULL && vars + 1u < ENV_MOST;) {
    char *value = fill(a, v, e->text != NULL ? e->text : "");
    size_t len = strlen(e->key) + strlen(value) + 2u;

    env[vars] = (char *)lab_alloc(len, 1u);
    (void)lab_format(env[vars++], len, "%s=%s", e->key, value);
    lab_free(value);

    /* After the last of the usual ones come those that keep a program on this computer */
    int last = e->next == NULL && here != NULL && e != here->last;

    e = last ? here->first : e->next;
  }

  (void)lab_format(name, sizeof(name), "%s %s", a->name, COMMAND_NAMES[kind]);

  process_plan plan = { name, (const char *const *)words, (const char *const *)env, v->folder, log, *limits, isolated, v->ports, v->port_count };
  lab_process *p = process_start(&plan, why);

  for (uint32_t i = 0u; i < WORDS_MOST; ++i) {
    lab_free(words[i]);
  }

  for (uint32_t i = 0u; i < ENV_MOST; ++i) {
    lab_free(env[i]);
  }

  return p;
}
