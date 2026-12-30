/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Commands that look into programs: how fast, how much, how alike, and how safe.
 */
#include <stdlib.h>
#include <string.h>

#include "cli.h"

#define LIST_MOST 8u

/* Words with commas between them. The copy they point into lives as long as the program. */
static uint32_t split(const char *text, const char *out[LIST_MOST]) {
  char *copy = text != NULL ? lab_copy(text) : NULL;
  uint32_t count = 0u;

  for (char *word = copy; word != NULL && count < LIST_MOST;) {
    char *comma = strchr(word, ',');

    out[count++] = word;

    if (comma != NULL) {
      *comma = '\0';
    }

    word = comma != NULL ? comma + 1 : NULL;
  }

  return count;
}

/* The report also goes to a run of its own */
static int finish(cli *c, lab_result *r, const char *name) {
  char folder[LAB_PATH_BYTES];
  char why[256] = "";

  if (workspace_run(&c->place, name, folder, why) == 0) {
    result_set(r, "folder", json_text(folder));
    (void)report_save(result_json(r), folder);
  }

  return cli_result(c, r);
}

int command_benchmark(cli *c) {
  char path[LAB_PATH_BYTES];
  benchmark_plan plan = { .path = path, .repeats = (uint32_t)cli_number("repeat", c->repeat, 10u, 1u, 1000u) };

  if (c->count != 1u || cli_find(c, c->words[0], path) != 0) {
    return cli_usage("benchmark needs a scenario");
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "benchmark");

  plan.implementation_count = split(c->with, plan.implementations);
  workspace_note(&c->place, "benchmark of %s, %u repetitions", c->words[0], plan.repeats);
  benchmark_run(&plan, &c->run, r);

  return finish(c, r, "benchmark");
}

int command_stress(cli *c) {
  char path[LAB_PATH_BYTES];

  if (c->count != 1u || cli_find(c, c->words[0], path) != 0) {
    return cli_usage("stress needs a scenario");
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "stress");

  workspace_note(&c->place, "stress of %s along %s", c->words[0], c->vary != NULL ? c->vary : "every dimension");
  stress_run(path, c->vary, c->values, &c->run, r);

  return finish(c, r, "stress");
}

int command_conformance(cli *c) {
  static const char *const ALL[] = { "model", "pudn", "pudn-node", "reference-peer" };

  const char *const *names = c->count > 0u ? c->words : ALL;

  uint32_t count = c->count > 0u ? c->count : (uint32_t)LAB_COUNT(ALL);

  if (count > LIST_MOST) {
    return cli_usage("at most %u implementations at once", LIST_MOST);
  }

  if (cli_workspace(c) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "conformance");

  workspace_note(&c->place, "conformance of %u implementations", count);
  conformance_run(names, count, c->only, cli_number("seed", c->seed, 1u, 0u, UINT64_MAX), &c->run, r);

  return finish(c, r, "conformance");
}

int command_security(cli *c) {
  char folder[LAB_PATH_BYTES];
  char why[256] = "";
  uint32_t known = c->only == NULL;

  for (uint32_t i = 0u; attack_at(i) != NULL; ++i) {
    known |= c->only != NULL && strcmp(c->only, attack_at(i)->name) == 0;
  }

  if (c->count != 1u || !known) {
    return cli_usage(known ? "security needs an implementation" : "there is no such attack");
  }

  if (cli_workspace(c) != 0 || workspace_run(&c->place, "security", folder, why) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "security");
  real_options real = c->run.real;

  real.folder = folder;
  workspace_note(&c->place, "attacks on %s, on this computer only", c->words[0]);
  result_set(r, "implementation", json_text(c->words[0]));
  result_set(r, "environment", environment_json(&c->run));
  attacks_run(&real, c->words[0], c->only, cli_number("seed", c->seed, 1u, 0u, UINT64_MAX), r);
  result_set(r, "folder", json_text(folder));
  (void)report_save(result_json(r), folder);

  return cli_result(c, r);
}

/* One target of a fuzz program. The corpus is the folder with the name of the target. */
static void fuzz_one(cli *c, const char *program, const char *target, const char *folder, json *table, lab_result *r) {
  char corpus[LAB_PATH_BYTES];
  char home[LAB_PATH_BYTES];
  char base[LAB_PATH_BYTES];
  fuzz_counts n;

  lab_join(base, c->scenarios, "../corpus");
  lab_join(corpus, c->corpus != NULL ? c->corpus : base, target);
  lab_join(home, folder, target);
  (void)lab_make_folder(home);

  fuzz_plan plan = {
    .program = program, .target = target, .corpus = corpus, .folder = home, .seed = cli_number("seed", c->seed, 1u, 0u, UINT64_MAX),
    .runs = cli_number("runs", c->runs, 100000u, 1u, UINT64_MAX), .time = cli_number("time", c->seconds, 0u, 0u, 864000u) * LAB_SECOND, .largest = 65536u, .grows = c->grow
  };

  uint64_t begun = lab_now_us();

  (void)fuzz_run(&plan, r, &n);

  json *row = table_row(table);

  json_add(row, json_text(target));
  json_add(row, json_whole(n.runs));
  json_add(row, json_whole(n.corpus));
  json_add(row, json_whole(n.interesting));
  json_add(row, json_whole(n.edges));
  json_add(row, json_whole(n.findings));
  json_add(row, json_number((double)((lab_now_us() - begun) / 100000u) / 10.0));

  if (!c->quiet) {
    fprintf(stderr, "%-12s %10llu inputs %5u places %3u findings\n", target, (unsigned long long)n.runs, n.edges, n.findings);
  }
}

int command_fuzz(cli *c) {
  static const char *const COLUMNS[] = { "target", "inputs", "corpus", "interesting", "places reached", "findings", "seconds", NULL };
  char program[LAB_PATH_BYTES];
  char folder[LAB_PATH_BYTES];
  char leaf[64];
  char why[256] = "";

  if (c->count < 1u || c->count > 3u) {
    return cli_usage("fuzz needs engine, own or planted, then a target or none, then an input to try again or none");
  }

  if (strchr(c->words[0], '/') != NULL) {
    (void)lab_format(program, sizeof(program), "%s", c->words[0]);
  } else {
    (void)lab_format(leaf, sizeof(leaf), "fuzz-%.40s", c->words[0]);
    lab_join(program, c->fuzzers, leaf);
  }

  if (!lab_exists(program)) {
    fprintf(stderr, "pssl: %s is not built; packages/lab/fuzz/build.sh does it\n", program);

    return result_exit(CHECK_ENVIRONMENT);
  }

  if (cli_workspace(c) != 0 || workspace_run(&c->place, "fuzz", folder, why) != 0) {
    return result_exit(CHECK_ENVIRONMENT);
  }

  lab_result *r = result_new(NULL, "fuzz");

  workspace_note(&c->place, "fuzz %s", c->words[0]);
  result_set(r, "seed", json_whole(cli_number("seed", c->seed, 1u, 0u, UINT64_MAX)));
  result_set(r, "environment", environment_json(&c->run));

  if (c->count == 3u) {
    char signature[65] = "";
    char plain[200] = "";
    int broken = fuzz_replay(program, c->words[1], c->words[2], folder, signature, plain);

    result_check(r, c->words[1], broken < 0 ? CHECK_ENVIRONMENT : broken ? CHECK_FAILED : CHECK_PASSED, EVIDENCE_PROCESS, "%s", plain);

    return cli_result(c, r);
  }

  json *table = result_table(r, "Search", COLUMNS);
  char *targets = c->count == 2u ? lab_copy(c->words[1]) : fuzz_targets(program, folder);

  for (char *target = targets; target != NULL && *target != '\0' && !platform_cancelled();) {
    size_t len = strcspn(target, "\n");
    char *next = target[len] != '\0' ? target + len + 1u : NULL;

    target[len] = '\0';
    fuzz_one(c, program, target, folder, table, r);
    target = next;
  }

  if (targets == NULL) {
    result_check(r, "targets", CHECK_ENVIRONMENT, EVIDENCE_PROCESS, "the program does not run");
  }

  lab_free(targets);

  if (fuzz_open_to_all() != NULL) {
    result_note(r, "The fuzz programs ran without walls around them: %s.", fuzz_open_to_all());
  }

  result_note(r, "That nothing broke says so for the inputs that were tried, and for no others.");
  result_set(r, "folder", json_text(folder));
  (void)report_save(result_json(r), folder);

  return cli_result(c, r);
}

int command_network(cli *c) {
  static const char *const WALL_WORDS[] = { "yes", "no", "partly" };
  const char *what = c->count > 0u ? c->words[0] : "profiles";

  if (strcmp(what, "profiles") == 0) {
    for (uint32_t i = 0u; i < PROFILE_COUNT; ++i) {
      const lab_link *l = &PROFILES[i].link;

      printf("%-18s %10.1f ms  jitter %6.1f ms  loss %6.3f%%  %12llu bytes/s  %s\n", PROFILES[i].name, (double)l->latency / 1e3, (double)l->jitter / 1e3, l->loss * 100.0,
             (unsigned long long)l->bandwidth, PROFILES[i].about);
    }

    puts("\nThese are settings to begin from. They do not claim to be any real line.");

    return 0;
  }

  if (strcmp(what, "walls") == 0) {
    uint32_t count = 0u;
    const wall *walls = isolation_walls(&count);

    for (uint32_t i = 0u; i < count; ++i) {
      printf("%-7s %-56s %s\n", WALL_WORDS[walls[i].state], walls[i].what, walls[i].how);
    }

    return 0;
  }

  if (strcmp(what, "check") == 0) {
    if (cli_workspace(c) != 0) {
      return result_exit(CHECK_ENVIRONMENT);
    }

    lab_result *r = result_new(NULL, "calibration");

    calibrate_run(c->count > 1u ? c->words[1] : "pudn", &c->run, r);

    return finish(c, r, "calibration");
  }

  return cli_usage("network profiles, walls or check");
}

/* Participants for programs that somebody starts by hand */

static uint16_t port_option(const cli *c) { return (uint16_t)cli_number("port", c->port, 0u, 0u, 65535u); }

static int behaviour_option(const cli *c, behaviour_kind *out) {
  int kind = c->behaviour == NULL ? BEHAVIOUR_HONEST : cli_kind(BEHAVIOUR_NAMES, c->behaviour);

  *out = (behaviour_kind)kind;

  return kind >= 0 ? 0 : cli_usage("there is no behaviour %s", c->behaviour);
}

static void wait_for_end(const cli *c) {
  uint64_t end = c->seconds != NULL ? lab_now_us() + cli_number("time", c->seconds, 0u, 1u, 864000u) * LAB_SECOND : UINT64_MAX;

  fflush(stdout);

  while (!platform_cancelled() && lab_now_us() < end) {
    lab_sleep_us(50u * LAB_MS);
  }
}

static int node_serve(cli *c, const char *path) {
  char *data = NULL;
  size_t len = 0u;
  wire_object object;
  wire_link link;
  lab_text text = { NULL, 0u, 0u };
  const char *leaf = strrchr(path, '/') != NULL ? strrchr(path, '/') + 1 : path;
  peer_plan plan = { .object = &object, .misbehaves = 1.0, .seed = cli_number("seed", c->seed, 1u, 0u, UINT64_MAX) };

  if (behaviour_option(c, &plan.behaviour) != 0) {
    return EXIT_USAGE;
  }

  if (lab_read_file(path, 1u << 28, &data, &len) != 0 || len == 0u) {
    return cli_usage("%s cannot be read", path);
  }

  object_make(&object, leaf, (uint8_t *)data, len, (uint32_t)cli_number("size", c->size, 65536u, 64u, 4194304u));

  lab_peer *peer = peer_serve(&plan, port_option(c));

  object_link(&object, &link);
  (void)lab_format(link.peers[link.peer_count++], WIRE_ENDPOINT, "127.0.0.1:%u", peer_port(peer));
  link_write(&text, &link);
  printf("%.*s\n", (int)text.len, text.data);
  wait_for_end(c);

  peer_counts n = peer_stop(peer);

  fprintf(stderr, "%llu sessions, %llu refused, %llu blocks sent\n", (unsigned long long)n.greetings, (unsigned long long)n.refused, (unsigned long long)n.blocks);
  lab_text_free(&text);
  object_free(&object);

  return 0;
}

int command_node(cli *c) {
  if (c->count == 2u && strcmp(c->words[0], "serve") == 0) {
    return node_serve(c, c->words[1]);
  }

  return cli_usage("node serve FILE");
}

int command_relay(cli *c) {
  lab_relay_limits limits = { .connections = 1024u, .sessions = 512u, .queue = 1u << 20, .pending = 256u, .idle = 60u * LAB_SECOND };
  behaviour_kind conduct;

  if (c->count > 0u || behaviour_option(c, &conduct) != 0) {
    return EXIT_USAGE;
  }

  lab_meeting *relay = relay_start(&limits, conduct, port_option(c), cli_number("seed", c->seed, 1u, 0u, UINT64_MAX));

  printf("127.0.0.1:%u\n", meeting_port(relay));
  wait_for_end(c);

  meeting_counts n = meeting_stop(relay);

  fprintf(stderr, "%llu joined, %llu pairs, %llu bytes carried, %llu refused\n", (unsigned long long)n.joins, (unsigned long long)n.paired, (unsigned long long)n.bytes, (unsigned long long)n.refused);

  return 0;
}
