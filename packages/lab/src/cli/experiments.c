/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Commands about experiments: making, running, repeating, and telling of them.
 */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

#include "cli.h"

int cli_kind(const char *const *names, const char *name) {
  for (int i = 0; names[i] != NULL; ++i) {
    if (strcmp(names[i], name) == 0) {
      return i;
    }
  }

  return -1;
}

int cli_workspace(cli *c) {
  const char *folder = c->workspace != NULL ? c->workspace : getenv("PSSL_WORKSPACE");
  char why[256] = "";

  if (workspace_open(&c->place, folder != NULL && folder[0] != '\0' ? folder : "pssl-workspace", why) != 0) {
    fprintf(stderr, "pssl: %s\n", why);

    return -1;
  }

  c->run.workspace = &c->place;

  return 0;
}

int cli_show(const cli *c, const json *report) {
  lab_text text = { NULL, 0u, 0u };
  const char *verdict = json_str(report, "verdict", "");
  int kind = cli_kind(STATUS_NAMES, verdict);
  int rc = kind >= 0 ? result_exit((check_status)kind) : 0;

  report_make(c->format != NULL ? c->format : "text")(&text, report);

  if (c->output == NULL) {
    fwrite(text.data, 1u, text.len, stdout);
  } else if (lab_write_file(c->output, text.data, text.len, 0600u) != 0) {
    fprintf(stderr, "pssl: %s cannot be written\n", c->output);
    rc = result_exit(CHECK_ENVIRONMENT);
  } else if (!c->quiet) {
    printf("%s, see %s\n", verdict, c->output);
  }

  lab_text_free(&text);

  return rc;
}

int cli_result(const cli *c, lab_result *r) {
  int rc = cli_show(c, result_json(r));

  result_free(r);

  return rc;
}

int cli_find(const cli *c, const char *name, char out[LAB_PATH_BYTES]) {
  uint32_t count = 0u;
  int found = -1;

  if (strchr(name, '/') != NULL || strstr(name, ".json") != NULL) {
    (void)lab_format(out, LAB_PATH_BYTES, "%s", name);

    return lab_exists(out) ? 0 : -1;
  }

  char **files = scenario_files(c->scenarios, &count);

  for (uint32_t i = 0u; i < count; ++i) {
    const char *leaf = strrchr(files[i], '/') + 1;

    if (strncmp(leaf, name, strlen(name)) == 0 && strcmp(leaf + strlen(name), ".json") == 0) {
      (void)lab_format(out, LAB_PATH_BYTES, "%s", files[i]);
      found = 0;
    }

    lab_free(files[i]);
  }

  lab_free(files);

  return found;
}

int command_init(cli *c) {
  if (c->count > 0u) {
    c->workspace = c->words[0];
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  workspace_note(&c->place, "init");
  printf("The workspace is %s\n", c->place.folder);

  return 0;
}

/* Scenarios */

static const char TEMPLATE[] =
  "{\n"
  "  \"schema\": 1,\n"
  "  \"id\": \"%s\",\n"
  "  \"title\": \"One producer and three who download\",\n"
  "  \"category\": \"functional\",\n"
  "  \"mode\": \"logical\",\n"
  "  \"seed\": 1,\n"
  "  \"timeoutMs\": 60000,\n"
  "  \"object\": { \"size\": 1048576, \"blockSize\": 16384 },\n"
  "  \"participants\": [\n"
  "    { \"group\": \"producer\", \"roles\": [\"producer\"], \"count\": 1 },\n"
  "    { \"group\": \"people\", \"roles\": [\"peer\"], \"count\": 3 }\n"
  "  ],\n"
  "  \"topology\": { \"kind\": \"mesh\" },\n"
  "  \"links\": [{ \"profile\": \"residential\" }],\n"
  "  \"faults\": [],\n"
  "  \"invariants\": [\"verified-only\", \"identity\", \"authorized\"],\n"
  "  \"expect\": [{ \"metric\": \"sim_transfer_completed\", \"min\": 3 }]\n"
  "}\n";

static int check_one(const cli *c, const char *path) {
  char why[256] = "";
  lab_scenario *s = scenario_load(path, why);

  if (s == NULL) {
    fprintf(stderr, "wrong   %s\n        %s\n", path, why);

    return 1;
  }

  if (!c->quiet) {
    printf("valid   %-32s %-9s tier %u  %s\n", s->id, MODE_NAMES[s->mode], scenario_tier(s), s->fingerprint);
  }

  scenario_free(s);

  return 0;
}

int command_scenario(cli *c) {
  const char *what = c->count > 0u ? c->words[0] : "";
  char path[LAB_PATH_BYTES];

  if (strcmp(what, "new") == 0 && c->count == 2u) {
    printf(TEMPLATE, c->words[1]);

    return 0;
  }

  if (strcmp(what, "show") == 0 && c->count == 2u) {
    char why[256] = "";
    lab_scenario *s = cli_find(c, c->words[1], path) == 0 ? scenario_load(path, why) : NULL;
    lab_text text = { NULL, 0u, 0u };

    if (s == NULL) {
      return cli_usage("%s", why[0] != '\0' ? why : "there is no such scenario");
    }

    json_write(&text, s->source, 1);
    printf("%.*s\n", (int)text.len, text.data);
    lab_text_free(&text);
    scenario_free(s);

    return 0;
  }

  if (strcmp(what, "check") == 0) {
    int wrong = 0;

    for (uint32_t i = 1u; i < c->count || (c->count == 1u && i == 1u); ++i) {
      uint32_t count = 0u;
      const char *from = c->count == 1u ? c->scenarios : cli_find(c, c->words[i], path) == 0 ? path : c->words[i];
      char **files = scenario_files(from, &count);

      if (count == 0u) {
        wrong = 1;
        fprintf(stderr, "wrong   %s\n        there is nothing\n", from);
      }

      for (uint32_t k = 0u; k < count; ++k) {
        wrong |= check_one(c, files[k]);
        lab_free(files[k]);
      }

      lab_free(files);
    }

    return wrong;
  }

  return cli_usage("scenario check, show, or new");
}

/* Running */

static int wanted(const cli *c, const char *path) {
  char why[256];
  lab_scenario *s = scenario_load(path, why);

  /* A scenario that is wrong is run, so that the report tells of it */
  if (s == NULL) {
    return 1;
  }

  int yes = (c->category == NULL || strcmp(CATEGORY_NAMES[s->category], c->category) == 0) && (c->match == NULL || strstr(s->id, c->match) != NULL) &&
            (c->tier == NULL || scenario_tier(s) == cli_number("tier", c->tier, 0u, 1u, 4u)) && (s->mode != MODE_NETWORK || c->allow_network || c->count > 0u);

  scenario_free(s);

  return yes;
}

static void tell_progress(const cli *c, const char *name, const run_outcome *out, uint64_t took) {
  if (!c->quiet) {
    fprintf(stderr, "%-17s %-36s %8.2f s%s%s\n", STATUS_NAMES[out->verdict], name, (double)took / 1e6, c->verbose ? "  " : "", c->verbose ? out->folder : "");
  }
}

int command_run(cli *c) {
  char *paths[4096];
  uint32_t count = 0u;
  char found[LAB_PATH_BYTES];

  if (c->category != NULL && cli_kind(CATEGORY_NAMES, c->category) < 0) {
    return cli_usage("there is no category %s", c->category);
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  for (uint32_t i = 0u; i < c->count || (c->count == 0u && i == 0u); ++i) {
    uint32_t more = 0u;
    const char *from = c->count == 0u ? c->scenarios : cli_find(c, c->words[i], found) == 0 ? found : c->words[i];
    char **files = scenario_files(from, &more);

    if (more == 0u) {
      lab_free(files);

      return cli_usage("there is no scenario %s", from);
    }

    for (uint32_t k = 0u; k < more; ++k) {
      if (count < LAB_COUNT(paths) && wanted(c, files[k])) {
        paths[count++] = files[k];
      } else {
        lab_free(files[k]);
      }
    }

    lab_free(files);
  }

  /* One experiment shows its own report, several a report on all of them */
  lab_result *suite = result_new(NULL, "suite");
  uint64_t begun = lab_now_us();
  int rc = 0;

  for (uint32_t i = 0u; i < count; ++i) {
    run_outcome out;
    uint64_t at = lab_now_us();
    const char *leaf = strrchr(paths[i], '/') != NULL ? strrchr(paths[i], '/') + 1 : paths[i];

    experiment_file(paths[i], &c->run, &out);

    const char *id = json_str(out.report, "scenario", leaf);

    if (count == 1u) {
      rc = cli_show(c, out.report);
    } else {
      const json *checks = json_get(out.report, "checks");
      const char *detail = "";

      for (const json *k = checks != NULL ? checks->first : NULL; k != NULL && detail[0] == '\0'; k = k->next) {
        detail = strcmp(json_str(k, "status", ""), STATUS_NAMES[out.verdict]) == 0 ? json_str(k, "detail", "") : "";
      }

      tell_progress(c, id, &out, lab_now_us() - at);
      result_check(suite, id, out.verdict, strcmp(json_str(out.report, "fidelity", ""), "logical") == 0 ? EVIDENCE_SIMULATED : EVIDENCE_PROCESS, "%s mode; %.200s%s%.100s",
                   json_str(out.report, "fidelity", "no"), detail, out.verdict != CHECK_PASSED ? "; see " : "",
                   out.verdict != CHECK_PASSED && strrchr(out.folder, '/') != NULL ? strrchr(out.folder, '/') + 1 : "");
    }

    json_free(out.report);
    lab_free(paths[i]);
  }

  if (count == 1u) {
    result_free(suite);

    return rc;
  }

  if (count == 0u) {
    result_check(suite, "filters", CHECK_NOT_EXECUTED, EVIDENCE_UNVERIFIED, "no scenario fits them");
  }

  result_metric(suite, "sim_scenarios_total", count, "scenarios", EVIDENCE_PROCESS);
  result_metric(suite, "sim_suite_duration", (double)(lab_now_us() - begun) / 1e6, "seconds", EVIDENCE_PROCESS);
  result_set(suite, "environment", environment_json(&c->run));
  result_note(suite, "Experiments of the logical mode run models only. Those of the process and mixed modes run programs on this computer, not over a real network.");

  return cli_result(c, suite);
}

int command_replay(cli *c) {
  if (c->count != 1u) {
    return cli_usage("replay needs the folder of a run or of a bundle");
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "replay");

  replay_run(c->words[0], &c->run, r);

  return cli_result(c, r);
}

/* Telling */

static void list_kinds(const char *title, const char *const *names) {
  printf("%s\n ", title);

  for (uint32_t i = 0u; names[i] != NULL; ++i) {
    printf(" %s", names[i]);
  }

  puts("");
}

static int list_folder(const char *path, const char *ending) {
  DIR *dir = opendir(path);
  struct dirent *e;

  while (dir != NULL && (e = readdir(dir)) != NULL) {
    size_t len = strlen(e->d_name);
    size_t cut = strlen(ending);

    if (e->d_name[0] != '.' && len > cut && strcmp(e->d_name + len - cut, ending) == 0) {
      printf("%.*s\n", (int)(len - cut), e->d_name);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }

  return 0;
}

int command_list(cli *c) {
  const char *what = c->count > 0u ? c->words[0] : "scenarios";
  char path[LAB_PATH_BYTES];

  if (strcmp(what, "scenarios") == 0) {
    uint32_t count = 0u;
    char **files = scenario_files(c->scenarios, &count);

    for (uint32_t i = 0u; i < count; ++i) {
      char why[256];
      lab_scenario *s = scenario_load(files[i], why);

      if (s != NULL && wanted(c, files[i])) {
        printf("%-34s %-16s %-8s tier %u  %s\n", s->id, CATEGORY_NAMES[s->category], MODE_NAMES[s->mode], scenario_tier(s), s->title);
      }

      scenario_free(s);
      lab_free(files[i]);
    }

    lab_free(files);

    return 0;
  }

  if (strcmp(what, "runs") == 0) {
    if (cli_workspace(c) != 0) {
      return result_exit(CHECK_ENVIRONMENT);
    }

    lab_join(path, c->place.folder, "runs");

    return list_folder(path, "");
  }

  if (strcmp(what, "attacks") == 0) {
    for (uint32_t i = 0u; attack_at(i) != NULL; ++i) {
      const lab_attack *attack = attack_at(i);

      printf("%-24s %-10s %s\n", attack->name, VICTIM_NAMES[attack->against], attack->about);
    }

    return 0;
  }

  if (strcmp(what, "adapters") == 0) {
    return list_folder(c->adapters, ".json");
  }

  if (strcmp(what, "targets") == 0) {
    static const char *const PROGRAMS[] = { "engine", "own", "planted" };

    for (uint32_t i = 0u; i < LAB_COUNT(PROGRAMS); ++i) {
      char leaf[32];

      (void)lab_format(leaf, sizeof(leaf), "fuzz-%s", PROGRAMS[i]);
      lab_join(path, c->fuzzers, leaf);

      char *targets = lab_exists(path) ? fuzz_targets(path, c->fuzzers) : NULL;

      printf("%s\n%s", PROGRAMS[i], targets != NULL ? targets : "not built, see packages/lab/fuzz/build.sh\n");
      lab_free(targets);
    }

    return 0;
  }

  if (strcmp(what, "instruments") == 0) {
    instrument found[INSTRUMENTS_MOST];
    char folder[LAB_PATH_BYTES];
    char why[256] = "";

    if (cli_workspace(c) != 0 || workspace_run(&c->place, "instruments", folder, why) != 0) {
      return result_exit(CHECK_ENVIRONMENT);
    }

    uint32_t count = instruments_look(folder, found, INSTRUMENTS_MOST);

    for (uint32_t i = 0u; i < count; ++i) {
      printf("%-4s %-34s %s\n", found[i].state == WALL_YES ? "yes" : "no", found[i].what, found[i].how);
    }

    return 0;
  }

  if (strcmp(what, "kinds") == 0) {
    list_kinds("modes", MODE_NAMES);
    list_kinds("categories", CATEGORY_NAMES);
    list_kinds("roles", ROLE_NAMES);
    list_kinds("behaviours", BEHAVIOUR_NAMES);
    list_kinds("topologies", TOPOLOGY_NAMES);
    list_kinds("faults", FAULT_NAMES);
    list_kinds("invariants", INVARIANT_NAMES);
    list_kinds("defects", DEFECT_NAMES);
    list_kinds("dimensions of stress", STRESS_NAMES);
    list_kinds("conformance tests", CONFORMANCE_NAMES);
    list_kinds("formats", REPORT_FORMATS);

    return 0;
  }

  return cli_usage("list scenarios, runs, attacks, targets, adapters, instruments or kinds");
}

static int inspect_scenario(const char *path) {
  char why[256] = "";
  lab_scenario *s = scenario_load(path, why);

  if (s == NULL) {
    return cli_usage("%s", why);
  }

  printf("%s\n%s\n\n  category     %s, tier %u\n  mode         %s\n  seed         %llu\n  time         %.1f s\n  object       %llu bytes in blocks of %llu\n  topology     %s\n  fingerprint  %s\n\n",
         s->id, s->title, CATEGORY_NAMES[s->category], scenario_tier(s), MODE_NAMES[s->mode], (unsigned long long)s->seed, (double)s->timeout / 1e6,
         (unsigned long long)s->object_bytes, (unsigned long long)s->block_bytes, TOPOLOGY_NAMES[s->topology.kind], s->fingerprint);

  for (uint32_t i = 0u; i < s->group_count; ++i) {
    const lab_group *g = &s->groups[i];

    printf("  %6u %-16s %-14s %-12s", g->count, g->name, g->implementation, BEHAVIOUR_NAMES[g->behaviour]);

    for (uint32_t role = 0u; ROLE_NAMES[role] != NULL; ++role) {
      if (HAS_ROLE(g->roles, role)) {
        printf(" %s", ROLE_NAMES[role]);
      }
    }

    puts("");
  }

  puts("");

  for (uint32_t i = 0u; i < s->line_count; ++i) {
    const lab_line *l = &s->lines[i];

    printf("  line %s to %s: %llu bytes/s, %.1f ms, jitter %.1f ms, loss %.3g\n", l->from[0] != '\0' ? l->from : "anybody", l->to[0] != '\0' ? l->to : "anybody",
           (unsigned long long)l->link.bandwidth, (double)l->link.latency / 1e3, (double)l->link.jitter / 1e3, l->link.loss);
  }

  for (uint32_t i = 0u; i < s->fault_count; ++i) {
    printf("  %8.1f s  %s %s\n", (double)s->faults[i].at / 1e6, FAULT_NAMES[s->faults[i].action], s->faults[i].group);
  }

  scenario_free(s);

  return 0;
}

/* The report that a path leads to: a file, or the one of a run */
static json *find_report(const cli *c, const char *name) {
  char path[LAB_PATH_BYTES];
  char why[160];

  lab_join(path, name, "report.json");

  if (!lab_exists(path)) {
    char runs[LAB_PATH_BYTES];

    lab_join(runs, c->workspace != NULL ? c->workspace : "pssl-workspace", "runs");
    lab_join(runs, runs, name);
    lab_join(path, runs, "report.json");
  }

  json *report = json_load(lab_exists(path) ? path : name, why);

  /* It may come from somebody else, and a terminal obeys what it is shown */
  json_clean(report);

  return report;
}

int command_inspect(cli *c) {
  char path[LAB_PATH_BYTES];

  if (c->count != 1u) {
    return cli_usage("inspect needs a scenario, a run or a bundle");
  }

  json *report = find_report(c, c->words[0]);

  if (report != NULL && json_get(report, "checks") != NULL) {
    cli_show(c, report);
    json_free(report);

    return 0;
  }

  json_free(report);

  return cli_find(c, c->words[0], path) == 0 ? inspect_scenario(path) : cli_usage("there is no %s", c->words[0]);
}

int command_report(cli *c) {
  json *report = c->count == 1u ? find_report(c, c->words[0]) : NULL;

  if (report == NULL || json_get(report, "checks") == NULL) {
    json_free(report);

    return cli_usage("report needs a run, a bundle or the file of a report");
  }

  int rc = cli_show(c, report);

  json_free(report);

  return rc;
}

int command_cleanup(cli *c) {
  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  clean_counts n = workspace_clean(&c->place, c->all);

  workspace_note(&c->place, "cleanup, %u programs ended, %u runs removed", n.programs, n.runs);
  printf("%u programs ended, %u runs removed\n", n.programs, n.runs);

  return 0;
}
