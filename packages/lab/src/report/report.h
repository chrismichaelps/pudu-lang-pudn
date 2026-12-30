/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What came out of an experiment: measurements, checks and a trace, with how
 * each was obtained. Writers for every report format are made by name.
 */
#ifndef LAB_REPORT_H
#define LAB_REPORT_H

#include "json.h"
#include "scenario.h"

/* Never passed merely because it could not run */
typedef enum { CHECK_PASSED, CHECK_FAILED, CHECK_INCONCLUSIVE, CHECK_NOT_EXECUTED, CHECK_UNSUPPORTED, CHECK_ENVIRONMENT, CHECK_COUNT } check_status;
extern const char *const STATUS_NAMES[];

/* How a statement was obtained */
typedef enum { EVIDENCE_SIMULATED, EVIDENCE_PROCESS, EVIDENCE_NETWORK, EVIDENCE_INFERRED, EVIDENCE_UNVERIFIED } evidence_kind;
extern const char *const EVIDENCE_NAMES[];

typedef struct lab_result lab_result;

lab_result *result_new(const lab_scenario *scenario, const char *kind);
void result_free(lab_result *result);
void result_metric(lab_result *result, const char *name, double value, const char *unit, evidence_kind evidence);
int result_metric_get(const lab_result *result, const char *name, double *value);
void result_check(lab_result *result, const char *name, check_status status, evidence_kind evidence, const char *format, ...) __attribute__((format(printf, 5, 6)));
void result_note(lab_result *result, const char *format, ...) __attribute__((format(printf, 2, 3)));
/* Any further member, such as the environment or a table of implementations */
void result_set(lab_result *result, const char *name, json *value);
/* A table with a title, for comparisons; every format shows it. Rows take their cells in the order of the columns. */
json *result_table(lab_result *result, const char *title, const char *const *columns);
json *table_row(json *table);

/* Checks what the scenario expects of the measurements */
void result_expect(lab_result *result, const lab_scenario *scenario, evidence_kind evidence);
/* Failed beats environment error beats inconclusive beats passed */
check_status result_verdict(const lab_result *result);
/* The exit status of the program for this verdict */
int result_exit(check_status verdict);
const json *result_json(lab_result *result);

/* A saved report in json, csv, text or markdown; NULL for a format nobody knows */
typedef void (*report_writer)(lab_text *out, const json *report);
report_writer report_make(const char *format);
extern const char *const REPORT_FORMATS[];
/* Writes every format under the folder */
int report_save(const json *report, const char *folder);

/* Repeated measurements */
typedef struct { double mean, median, least, most, deviation, p95; uint32_t count; } lab_summary;
lab_summary summary_of(double *values, uint32_t count);
json *summary_json(const lab_summary *summary);

/* Everybody who wants to see events as they happen gets each one, in order */
typedef struct {
  uint64_t number;
  uint64_t at;             /* Microseconds since the start */
  uint32_t who;
  uint32_t other;
  const char *kind;
  uint64_t value;
  uint8_t severity;        /* 0 ordinary, 1 worth a look, 2 a violation */
} lab_event;

typedef struct lab_trace lab_trace;
lab_trace *trace_new(const char *path, uint64_t most_lines, const char *scenario_id);
void trace_event(lab_trace *trace, uint64_t at, const char *kind, uint32_t who, uint32_t other, uint64_t value, uint8_t severity);
uint64_t trace_count(const lab_trace *trace);
/* Closes it and tells the digest of every event, kept or not */
void trace_end(lab_trace *trace, char digest[65]);
#define TRACE_NOBODY 0xffffffffu

#endif
