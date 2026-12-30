/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * One experiment, always in the same ten steps. What differs between the modes
 * is only who carries it out, and that is chosen by the name of the mode.
 */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "run.h"

#define FILES_MOST 4096u
#define NODE_BYTES 4096u

typedef struct {
  json *document;
  const char *name;
  const run_options *options;
  run_outcome *out;
  lab_scenario *scenario;
  lab_result *result;
  json *steps;
  char why[256];
} run;

/* Who carries out an experiment */
typedef void (*mode_runner)(const lab_scenario *scenario, const real_options *options, lab_result *result);

static void run_model(const lab_scenario *s, const real_options *options, lab_result *r) { logical_run(s, options->folder, options->trace_lines, r); }

static mode_runner mode_make(mode_kind kind) {
  static const mode_runner RUNNERS[] = { [MODE_LOGICAL] = run_model, [MODE_PROCESS] = real_run, [MODE_MIXED] = real_run, [MODE_NETWORK] = real_run };

  return RUNNERS[kind];
}

int run_change(run_options *options, const char *place, const char *value) {
  if (options->change_count >= LAB_COUNT(options->places)) {
    return -1;
  }

  options->places[options->change_count] = place;
  options->values[options->change_count++] = value;

  return 0;
}

/* The steps before the experiment itself. Each returns 0, or tells why it goes no further. */

static check_status validate(run *r) {
  json *document = r->document;

  r->document = NULL;

  if (document == NULL) {
    return CHECK_ENVIRONMENT;
  }

  for (uint32_t i = 0u; i < r->options->change_count; ++i) {
    if (scenario_change(document, r->options->places[i], r->options->values[i], r->why) != 0) {
      json_free(document);

      return CHECK_ENVIRONMENT;
    }
  }

  r->scenario = scenario_from(document, r->why);

  return r->scenario != NULL ? CHECK_PASSED : CHECK_ENVIRONMENT;
}

/* Whether this computer can carry it, before anything is made */
static check_status check_resources(run *r) {
  const lab_scenario *s = r->scenario;
  char system[128];
  char machine[64];
  uint32_t processors = 0u;
  uint64_t memory = 0u;
  struct statvfs disk;
  uint64_t wanted = s->mode == MODE_LOGICAL ? (uint64_t)s->node_count * NODE_BYTES : 0u;

  platform_describe(system, machine, &processors, &memory);

  if (memory > 0u && wanted > memory / 2u) {
    (void)lab_format(r->why, sizeof(r->why), "%u participants need more than half of the memory of this computer", s->node_count);

    return CHECK_ENVIRONMENT;
  }

  /* Every participant may keep a whole copy of the object */
  uint64_t space = s->mode == MODE_LOGICAL ? 1u << 20 : (s->object_bytes + (1u << 20)) * (s->node_count + 1u);

  if (statvfs(r->options->workspace->folder, &disk) == 0 && (uint64_t)disk.f_bavail * disk.f_frsize < space) {
    (void)lab_format(r->why, sizeof(r->why), "the disk has no room for %llu MiB", (unsigned long long)(space >> 20));

    return CHECK_ENVIRONMENT;
  }

  return CHECK_PASSED;
}

static check_status prepare(run *r) { return workspace_run(r->options->workspace, r->scenario->id, r->out->folder, r->why) == 0 ? CHECK_PASSED : CHECK_ENVIRONMENT; }

/* Participants, topology, execution, events and judgement */
static check_status execute(run *r) {
  real_options real = r->options->real;

  real.folder = r->out->folder;
  workspace_note(r->options->workspace, "run %s, mode %s, seed %llu%s", r->scenario->id, MODE_NAMES[r->scenario->mode], (unsigned long long)r->scenario->seed,
                 real.allow_network ? ", other computers allowed" : "");

  lab_text unused = { NULL, 0u, 0u };

  scenario_unused(r->scenario, &unused);

  if (unused.len > 0u) {
    result_check(r->result, "settings carried out", CHECK_UNSUPPORTED, EVIDENCE_UNVERIFIED, "without effect in the %s mode: %.300s", MODE_NAMES[r->scenario->mode], unused.data);
  }

  lab_text_free(&unused);
  mode_make(r->scenario->mode)(r->scenario, &real, r->result);

  return CHECK_PASSED;
}

static const struct { const char *names[5]; check_status (*work)(run *r); } STEPS[] = {
  { { "scenario validation", NULL }, validate },
  { { "resource validation", NULL }, check_resources },
  { { "environment preparation", NULL }, prepare },
  { { "participants, topology and execution", "event collection", "assertion evaluation", NULL }, execute }
};

static void note_step(run *r, const char *name, check_status status, uint64_t took) {
  json *step = json_add(r->steps, json_new(JSON_OBJECT));

  json_set(step, "step", json_text(name));
  json_set(step, "status", json_text(STATUS_NAMES[status]));
  json_set(step, "ms", json_number((double)(took / 100u) / 10.0));
}

/* Always, whatever happened before */
static void clean_up(run *r) {
  char ledger[LAB_PATH_BYTES];
  uint64_t begun = lab_now_us();
  uint32_t left = 0u;

  if (r->out->folder[0] != '\0') {
    lab_join(ledger, r->out->folder, "processes");
    left = process_end_leftovers(ledger);
    (void)lab_remove_tree(ledger);
  }

  if (left > 0u) {
    result_check(r->result, "cleanup", CHECK_FAILED, EVIDENCE_PROCESS, "%u programs were left and had to be ended", left);
  }

  note_step(r, "cleanup", left > 0u ? CHECK_FAILED : CHECK_PASSED, lab_now_us() - begun);
}

static void tell(run *r) {
  char path[LAB_PATH_BYTES];

  result_set(r->result, "lifecycle", r->steps);
  r->out->verdict = result_verdict(r->result);

  if (r->out->folder[0] != '\0') {
    result_set(r->result, "folder", json_text(r->out->folder));
    result_set(r->result, "environment", environment_json(r->options));

    if (r->scenario != NULL) {
      result_set(r->result, "implementations", implementations_json(r->scenario, r->options));
    }
  }

  r->out->report = json_clone(result_json(r->result));

  if (r->out->folder[0] != '\0') {
    (void)report_save(r->out->report, r->out->folder);

    if (r->scenario != NULL) {
      lab_text text = { NULL, 0u, 0u };

      json_write(&text, r->scenario->source, 1);
      lab_join(path, r->out->folder, "scenario.json");
      (void)lab_write_file(path, text.data, text.len, 0600u);
      lab_text_free(&text);
      lab_join(path, r->out->folder, "bundle");

      if (r->options->bundles || r->out->verdict != CHECK_PASSED) {
        (void)bundle_write(r->out->report, r->scenario, r->options, r->out->folder, path);
      }
    }
  }
}

void experiment_run(json *document, const char *name, const run_options *options, run_outcome *out) {
  run r = { .document = document, .name = name, .options = options, .out = out };

  *out = (run_outcome){ .verdict = CHECK_ENVIRONMENT };
  r.steps = json_new(JSON_ARRAY);

  check_status status = CHECK_PASSED;

  for (uint32_t i = 0u; i < LAB_COUNT(STEPS); ++i) {
    uint64_t begun = lab_now_us();

    if (status == CHECK_PASSED && platform_cancelled()) {
      status = CHECK_NOT_EXECUTED;
      (void)lab_format(r.why, sizeof(r.why), "somebody stopped it");
    }

    int runs = status == CHECK_PASSED;

    if (runs) {
      status = STEPS[i].work(&r);
    }

    if (i == 0u) {
      r.result = result_new(r.scenario, "experiment");
    }

    for (uint32_t k = 0u; STEPS[i].names[k] != NULL; ++k) {
      note_step(&r, STEPS[i].names[k], runs ? status : CHECK_NOT_EXECUTED, k == 0u ? lab_now_us() - begun : 0u);
    }

    if (runs && status != CHECK_PASSED) {
      result_check(r.result, STEPS[i].names[0], status, EVIDENCE_UNVERIFIED, "%s: %s", name, r.why);
    }
  }

  if (status == CHECK_NOT_EXECUTED) {
    result_check(r.result, "execution", status, EVIDENCE_UNVERIFIED, "%s: %s", name, r.why);
  }

  clean_up(&r);
  tell(&r);
  result_free(r.result);
  json_free(r.document);
  scenario_free(r.scenario);
}

void experiment_file(const char *path, const run_options *options, run_outcome *out) {
  char why[256] = "";
  json *document = scenario_join(path, why);

  if (document != NULL) {
    experiment_run(document, path, options, out);

    return;
  }

  lab_result *r = result_new(NULL, "experiment");

  *out = (run_outcome){ .verdict = CHECK_ENVIRONMENT };
  result_check(r, "scenario validation", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%s", why);
  out->report = json_clone(result_json(r));
  result_free(r);
}

uint32_t scenario_tier(const lab_scenario *s) {
  if (s->category == CATEGORY_LONG || s->category == CATEGORY_STRESS || s->category == CATEGORY_PERFORMANCE || s->node_count > 5000u) {
    return 4u;
  }

  if (s->mode == MODE_LOGICAL) {
    return 1u;
  }

  return s->category == CATEGORY_SECURITY || s->category == CATEGORY_FUZZING ? 3u : 2u;
}

/* Finding scenarios. A folder called parts holds pieces for others to include. */

static void look_in(const char *path, char **out, uint32_t *count, uint32_t depth) {
  struct stat st;

  if (stat(path, &st) != 0 || depth > 8u) {
    return;
  }

  if (S_ISREG(st.st_mode)) {
    if (*count < FILES_MOST) {
      out[(*count)++] = lab_copy(path);
    }

    return;
  }

  DIR *dir = opendir(path);
  struct dirent *e;

  while (dir != NULL && (e = readdir(dir)) != NULL) {
    size_t len = strlen(e->d_name);
    char next[LAB_PATH_BYTES];

    if (e->d_name[0] == '.' || strcmp(e->d_name, "parts") == 0) {
      continue;
    }

    lab_join(next, path, e->d_name);

    if (stat(next, &st) == 0 && (S_ISDIR(st.st_mode) || (len > 5u && strcmp(e->d_name + len - 5u, ".json") == 0))) {
      look_in(next, out, count, depth + 1u);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

char **scenario_files(const char *path, uint32_t *count) {
  char **out = (char **)lab_alloc(FILES_MOST, sizeof(char *));

  *count = 0u;
  look_in(path, out, count, 0u);
  qsort(out, *count, sizeof(char *), by_name);

  return out;
}
