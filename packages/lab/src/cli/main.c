/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Reads the command line and calls the command.
 */
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "cli.h"

static const struct { const char *name; command run; const char *takes; const char *about; } COMMANDS[] = {
  { "init", command_init, "[FOLDER]", "make a workspace" },
  { "scenario", command_scenario, "check|show|new NAME...", "check scenarios, show one with its parts joined, or print one to begin from" },
  { "run", command_run, "[SCENARIO|FOLDER]...", "run experiments; without a name all that the filters let through" },
  { "replay", command_replay, "RUN|BUNDLE", "run it again and compare" },
  { "list", command_list, "[scenarios|runs|attacks|targets|adapters|kinds]", "what there is" },
  { "inspect", command_inspect, "SCENARIO|RUN|BUNDLE", "what it is made of" },
  { "report", command_report, "RUN|FILE", "a report in another format" },
  { "benchmark", command_benchmark, "SCENARIO", "repeat it, and compare implementations with --with" },
  { "stress", command_stress, "SCENARIO", "raise the load, along one dimension with --vary" },
  { "conformance", command_conformance, "[IMPLEMENTATION]...", "every implementation against every other" },
  { "fuzz", command_fuzz, "PROGRAM [TARGET]", "search for inputs that break engine, own, or planted" },
  { "security", command_security, "IMPLEMENTATION", "known attacks against programs on this computer" },
  { "network", command_network, "profiles|walls|check", "named conditions, what isolates programs here, and whether the model fits" },
  { "node", command_node, "serve FILE", "a participant of the laboratory for another program to meet" },
  { "relay", command_relay, "", "a relay of the laboratory for another program to use" },
  { "cleanup", command_cleanup, "", "end what is left of runs; --all removes them too" }
};

typedef enum { OPTION_TEXT, OPTION_SWITCH, OPTION_SET, OPTION_PROGRAM } option_kind;

static const struct { const char *name; option_kind kind; size_t at; const char *about; } OPTIONS[] = {
  { "workspace", OPTION_TEXT, offsetof(cli, workspace), "folder for everything that is made; PSSL_WORKSPACE, or pssl-workspace" },
  { "adapters", OPTION_TEXT, offsetof(cli, adapters), "folder of the adapters" },
  { "scenarios", OPTION_TEXT, offsetof(cli, scenarios), "folder of the scenarios" },
  { "fuzzers", OPTION_TEXT, offsetof(cli, fuzzers), "folder of the fuzz programs" },
  { "mode", OPTION_TEXT, offsetof(cli, mode), "logical, process, mixed or network, instead of what the scenario says" },
  { "seed", OPTION_TEXT, offsetof(cli, seed), "whole number from which all chance comes" },
  { "timeout", OPTION_TEXT, offsetof(cli, timeout), "seconds an experiment may take" },
  { "memory", OPTION_TEXT, offsetof(cli, memory), "MiB for the laboratory and for each program" },
  { "events", OPTION_TEXT, offsetof(cli, events), "lines of events kept for each run" },
  { "set", OPTION_SET, 0u, "PLACE=VALUE changes the scenario, such as participants.1.count=50" },
  { "program", OPTION_PROGRAM, 0u, "NAME=PATH runs another build of an implementation" },
  { "format", OPTION_TEXT, offsetof(cli, format), "text, json, csv or markdown" },
  { "output", OPTION_TEXT, offsetof(cli, output), "file for the report instead of the terminal" },
  { "category", OPTION_TEXT, offsetof(cli, category), "only scenarios of this category" },
  { "tier", OPTION_TEXT, offsetof(cli, tier), "only scenarios of this tier, from 1 to 4" },
  { "match", OPTION_TEXT, offsetof(cli, match), "only scenarios with this in their id" },
  { "repeat", OPTION_TEXT, offsetof(cli, repeat), "repetitions" },
  { "with", OPTION_TEXT, offsetof(cli, with), "implementations to compare, with commas between" },
  { "vary", OPTION_TEXT, offsetof(cli, vary), "a dimension, or a place in the scenario" },
  { "values", OPTION_TEXT, offsetof(cli, values), "its values, with commas between" },
  { "corpus", OPTION_TEXT, offsetof(cli, corpus), "folder of inputs to begin from" },
  { "runs", OPTION_TEXT, offsetof(cli, runs), "inputs for each target" },
  { "time", OPTION_TEXT, offsetof(cli, seconds), "seconds for each target" },
  { "only", OPTION_TEXT, offsetof(cli, only), "one attack or one test" },
  { "port", OPTION_TEXT, offsetof(cli, port), "port on this computer" },
  { "size", OPTION_TEXT, offsetof(cli, size), "bytes of a block" },
  { "behaviour", OPTION_TEXT, offsetof(cli, behaviour), "how a participant of the laboratory behaves" },
  { "bundle", OPTION_SWITCH, offsetof(cli, bundle), "write a reproduction bundle even when all passed" },
  { "grow", OPTION_SWITCH, offsetof(cli, grow), "keep new interesting inputs in the corpus" },
  { "all", OPTION_SWITCH, offsetof(cli, all), "everything" },
  { "allow-network", OPTION_SWITCH, offsetof(cli, allow_network), "experiments of the network mode may reach other computers" },
  { "verbose", OPTION_SWITCH, offsetof(cli, verbose), "tell more while it runs" },
  { "quiet", OPTION_SWITCH, offsetof(cli, quiet), "print nothing but the report" }
};

static void help(void) {
  puts("PUDN Simulation & Security Laboratory " LAB_VERSION "\n\nUsage: pssl COMMAND [WORDS] [OPTIONS]\n");

  for (uint32_t i = 0u; i < LAB_COUNT(COMMANDS); ++i) {
    printf("  %-12s %-24s %s\n", COMMANDS[i].name, strlen(COMMANDS[i].takes) > 24u ? "" : COMMANDS[i].takes, COMMANDS[i].about);
  }

  puts("\nOptions\n");

  for (uint32_t i = 0u; i < LAB_COUNT(OPTIONS); ++i) {
    printf("  --%-14s %s\n", OPTIONS[i].name, OPTIONS[i].about);
  }

  puts("\nExit status: 0 passed, 1 failed, 2 wrong use, 3 the environment did not allow it, 4 inconclusive, 5 not executed, 77 unsupported.\n"
       "Nothing leaves this computer unless a scenario of the network mode runs with --allow-network.");
}

int cli_usage(const char *format, ...) {
  va_list args;

  va_start(args, format);
  fputs("pssl: ", stderr);
  vfprintf(stderr, format, args);
  va_end(args);
  fputs("\nTry pssl help.\n", stderr);

  return EXIT_USAGE;
}

uint64_t cli_number(const char *name, const char *text, uint64_t otherwise, uint64_t least, uint64_t most) {
  char *end = NULL;

  if (text == NULL) {
    return otherwise;
  }

  errno = 0;

  unsigned long long value = strtoull(text, &end, 10);

  if (text[0] < '0' || text[0] > '9' || *end != '\0' || errno != 0 || value < least || value > most) {
    exit(cli_usage("--%s must be a whole number from %llu to %llu", name, (unsigned long long)least, (unsigned long long)most));
  }

  return value;
}

static int read_option(cli *c, int argc, char **argv, int *at) {
  char name[32];
  const char *word = argv[*at] + 2;
  size_t len = strcspn(word, "=");
  const char *value = word[len] == '=' ? word + len + 1u : NULL;

  if (strcmp(argv[*at], "-v") == 0) {
    c->verbose = 1;

    return 0;
  }

  (void)lab_format(name, sizeof(name), "%.*s", (int)len, word);

  for (uint32_t i = 0u; i < LAB_COUNT(OPTIONS); ++i) {
    if (strcmp(OPTIONS[i].name, name) != 0) {
      continue;
    }

    if (OPTIONS[i].kind == OPTION_SWITCH) {
      *(int *)((char *)c + OPTIONS[i].at) = 1;

      return value == NULL ? 0 : cli_usage("--%s takes no value", name);
    }

    if (value == NULL && *at + 1 < argc) {
      value = argv[++*at];
    }

    if (value == NULL) {
      return cli_usage("--%s needs a value", name);
    }

    if (OPTIONS[i].kind == OPTION_TEXT) {
      *(const char **)((char *)c + OPTIONS[i].at) = value;

      return 0;
    }

    char *equals = strchr(value, '=');

    if (equals == NULL || equals == value) {
      return cli_usage("--%s needs NAME=VALUE", name);
    }

    if (OPTIONS[i].kind == OPTION_PROGRAM) {
      if (c->run.real.override_count >= LAB_COUNT(c->run.real.overrides)) {
        return cli_usage("--program was given too often");
      }

      c->run.real.overrides[c->run.real.override_count++] = value;

      return 0;
    }

    *equals = '\0';

    return run_change(&c->run, value, equals + 1) == 0 ? 0 : cli_usage("--set was given too often");
  }

  return cli_usage("there is no option %s", argv[*at]);
}

/* Beside the program lies its source, unless the options say otherwise */
static void find_folders(cli *c) {
  static const char *const NAMES[] = { "adapters", "scenarios", "dist" };
  const char **places[] = { &c->adapters, &c->scenarios, &c->fuzzers };
  char self[LAB_PATH_BYTES] = ".";

  (void)platform_self(self);

  for (uint32_t i = 0u; i < LAB_COUNT(NAMES); ++i) {
    char above[LAB_PATH_BYTES];
    char resolved[LAB_PATH_BYTES + 64u];

    lab_join(above, self, "..");
    lab_join(c->folders[i], above, NAMES[i]);

    if (*places[i] == NULL) {
      *places[i] = c->folders[i];
    }

    if (strlen(*places[i]) < LAB_PATH_BYTES && realpath(*places[i], resolved) != NULL) {
      (void)lab_format(c->folders[i], sizeof(c->folders[i]), "%s", resolved);
      *places[i] = c->folders[i];
    }
  }
}

static int apply_options(cli *c) {
  static const struct { const char *place; size_t at; uint64_t most; uint64_t unit; const char *name; } CHANGES[] = {
    { "seed", offsetof(cli, seed), 9007199254740991ull, 1u, "seed" }, { "timeoutMs", offsetof(cli, timeout), 86400u, 1000u, "timeout" },
    { "limits.memory", offsetof(cli, memory), 1u << 20, 1u << 20, "memory" }
  };

  find_folders(c);
  c->run.real.adapters = c->adapters;
  c->run.real.allow_network = c->allow_network;
  c->run.real.trace_lines = cli_number("events", c->events, 20000u, 0u, 100000000u);
  c->run.bundles = c->bundle;

  if (c->memory != NULL) {
    lab_memory_budget((size_t)cli_number("memory", c->memory, 0u, 16u, 1u << 20) << 20);
  }

  if (c->mode != NULL && run_change(&c->run, "mode", c->mode) != 0) {
    return cli_usage("--set was given too often");
  }

  for (uint32_t i = 0u; i < LAB_COUNT(CHANGES); ++i) {
    const char *text = *(const char **)((char *)c + CHANGES[i].at);

    if (text != NULL) {
      (void)lab_format(c->changes[i], sizeof(c->changes[i]), "%llu", (unsigned long long)(cli_number(CHANGES[i].name, text, 0u, i == 0u ? 0u : 1u, CHANGES[i].most) * CHANGES[i].unit));

      if (run_change(&c->run, CHANGES[i].place, c->changes[i]) != 0) {
        return cli_usage("--set was given too often");
      }
    }
  }

  return c->format != NULL && report_make(c->format) == NULL ? cli_usage("there is no format %s", c->format) : 0;
}

int main(int argc, char **argv) {
  static cli c;
  command run = NULL;

  if (argc < 2 || strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
    help();

    return argc < 2 ? EXIT_USAGE : 0;
  }

  if (strcmp(argv[1], "--version") == 0) {
    puts("pssl " LAB_VERSION);

    return 0;
  }

  for (uint32_t i = 0u; i < LAB_COUNT(COMMANDS); ++i) {
    run = strcmp(COMMANDS[i].name, argv[1]) == 0 ? COMMANDS[i].run : run;
  }

  if (run == NULL) {
    return cli_usage("there is no command %s", argv[1]);
  }

  for (int i = 2; i < argc; ++i) {
    if (argv[i][0] == '-' && argv[i][1] != '\0') {
      if (argv[i][1] != '-' && strcmp(argv[i], "-v") != 0) {
        return cli_usage("there is no option %s", argv[i]);
      }

      if (read_option(&c, argc, argv, &i) != 0) {
        return EXIT_USAGE;
      }
    } else if (c.count >= LAB_COUNT(c.words)) {
      return cli_usage("too many words");
    } else {
      c.words[c.count++] = argv[i];
    }
  }

  platform_catch_signals();

  int rc = apply_options(&c);

  if (rc == 0) {
    rc = run(&c);
  }

  lab_run_hooks();

  return rc;
}
