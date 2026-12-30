/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The controller. It takes an experiment through its steps in a workspace, and
 * builds everything larger, such as a comparison or a sweep, out of experiments.
 */
#ifndef LAB_RUN_H
#define LAB_RUN_H

#include "real.h"
#include "security.h"

/* A workspace is a folder that carries a mark. Nothing outside is written, and no folder without the mark is ever emptied. */
typedef struct {
  char folder[LAB_PATH_BYTES];
} lab_workspace;

/* Opens it. A folder that is missing or empty becomes one. */
int workspace_open(lab_workspace *workspace, const char *folder, char why[256]);

/* A new folder for one run, named after what runs */
int workspace_run(const lab_workspace *workspace, const char *name, char out[LAB_PATH_BYTES], char why[256]);

/* Writes down what somebody did here, with the time */
void workspace_note(const lab_workspace *workspace, const char *format, ...) __attribute__((format(printf, 2, 3)));

typedef struct {
  uint32_t programs;             /* Left by a run that was killed */
  uint32_t runs;
} clean_counts;

/* Ends programs that are left, and removes the runs when asked to */
clean_counts workspace_clean(const lab_workspace *workspace, int runs);

typedef struct {
  const lab_workspace *workspace;
  real_options real;             /* Its folder is chosen for every run */
  const char *places[32];        /* Changes to the document, each a place and a value */
  const char *values[32];
  uint32_t change_count;
  int bundles;                   /* Always, not only when something went wrong */
} run_options;

/* Changes to every experiment that runs with these options */
int run_change(run_options *options, const char *place, const char *value);

typedef struct {
  json *report;                  /* For the caller to free */
  check_status verdict;
  char folder[LAB_PATH_BYTES];
} run_outcome;

/* Takes over the document. The report exists whatever happens. */
void experiment_run(json *document, const char *name, const run_options *options, run_outcome *out);

/* The same from a file */
void experiment_file(const char *path, const run_options *options, run_outcome *out);

/* Which tier of checks a scenario belongs to, from 1 for the quick ones to 4 */
uint32_t scenario_tier(const lab_scenario *scenario);

/* The scenarios of a folder and those below it, sorted; the caller frees each and the list */
char **scenario_files(const char *path, uint32_t *count);

/* A report on other reports adds what the computer, the compiler and the revisions were */
json *environment_json(const run_options *options);

/* The programs that a scenario runs, each with the digest of its file */
json *implementations_json(const lab_scenario *scenario, const run_options *options);

/* Text without links, tokens and home folders */
void redact(lab_text *out, const char *text, size_t len);

/* A folder with everything to run an experiment again, and nothing secret */
int bundle_write(const json *report, const lab_scenario *scenario, const run_options *options, const char *run, const char *to);

/* Runs a bundle or a former run again and tells whether the same happens */
void replay_run(const char *path, const run_options *options, lab_result *result);

/* The same experiment many times, and with several implementations in the same places */
typedef struct {
  const char *path;
  uint32_t repeats;
  const char *implementations[8];
  uint32_t implementation_count;
} benchmark_plan;
void benchmark_run(const benchmark_plan *plan, const run_options *options, lab_result *result);

/* One experiment under growing load, along any of the dimensions */
extern const char *const STRESS_NAMES[];
void stress_run(const char *path, const char *dimension, const char *values, const run_options *options, lab_result *result);

/* Every implementation against every other, and each against the laboratory */
extern const char *const CONFORMANCE_NAMES[];
void conformance_run(const char *const *implementations, uint32_t count, const char *only, uint64_t seed, const run_options *options, lab_result *result);

/* The model of a line against a line between real programs */
void calibrate_run(const char *implementation, const run_options *options, lab_result *result);

#endif
