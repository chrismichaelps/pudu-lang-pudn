/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The pssl command: options that mean the same everywhere, and one function for
 * every command.
 */
#ifndef LAB_CLI_H
#define LAB_CLI_H

#include "run.h"

#define EXIT_USAGE 2

typedef struct {
  const char *words[64];         /* What is no option, after the command */
  uint32_t count;

  /* Texts; NULL when not given */
  const char *workspace;
  const char *adapters;
  const char *scenarios;
  const char *fuzzers;
  const char *mode;
  const char *seed;
  const char *timeout;
  const char *memory;
  const char *events;
  const char *format;
  const char *output;
  const char *category;
  const char *tier;
  const char *match;
  const char *repeat;
  const char *with;
  const char *vary;
  const char *values;
  const char *corpus;
  const char *runs;
  const char *seconds;
  const char *only;
  const char *port;
  const char *size;
  const char *behaviour;

  /* Switches */
  int verbose;
  int quiet;
  int allow_network;
  int bundle;
  int grow;
  int all;

  run_options run;
  lab_workspace place;
  char folders[3][LAB_PATH_BYTES];
  char changes[4][64];
} cli;

typedef int (*command)(cli *c);

/* Opens the workspace, as only some commands need one. Returns 0, or says why not. */
int cli_workspace(cli *c);

/* Shows a report in the format asked for, and gives the exit status for its verdict */
int cli_show(const cli *c, const json *report);
int cli_result(const cli *c, lab_result *result);
int cli_usage(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* A whole number option within limits. Ends the program when it is none. */
uint64_t cli_number(const char *name, const char *text, uint64_t otherwise, uint64_t least, uint64_t most);

/* The file of a scenario, given by its path or by its id. Returns 0 when there is one. */
int cli_find(const cli *c, const char *name, char out[LAB_PATH_BYTES]);
int cli_kind(const char *const *names, const char *name);

int command_init(cli *c);
int command_scenario(cli *c);
int command_run(cli *c);
int command_replay(cli *c);
int command_list(cli *c);
int command_inspect(cli *c);
int command_report(cli *c);
int command_benchmark(cli *c);
int command_stress(cli *c);
int command_conformance(cli *c);
int command_fuzz(cli *c);
int command_security(cli *c);
int command_network(cli *c);
int command_node(cli *c);
int command_relay(cli *c);
int command_cleanup(cli *c);

#endif
