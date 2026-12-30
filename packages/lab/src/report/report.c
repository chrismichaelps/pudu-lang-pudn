/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Results are one JSON document from the beginning, so every format tells the same.
 */
#include "report.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "digest.h"

const char *const STATUS_NAMES[] = { "passed", "failed", "inconclusive", "not executed", "unsupported", "environment error", NULL };
const char *const EVIDENCE_NAMES[] = { "simulated", "real process", "real network", "inferred", "unverified", NULL };

struct lab_result {
  json *whole;
  json *metrics;
  json *checks;
  json *notes;
};

lab_result *result_new(const lab_scenario *s, const char *kind) {
  char now[32];
  lab_result *r = (lab_result *)lab_alloc(1u, sizeof(*r));

  r->whole = json_new(JSON_OBJECT);
  lab_wall_time(now);
  json_set(r->whole, "report", json_text(kind));
  json_set(r->whole, "laboratory", json_text(LAB_VERSION));
  json_set(r->whole, "time", json_text(now));
  json_set(r->whole, "verdict", json_text(STATUS_NAMES[CHECK_NOT_EXECUTED]));

  if (s != NULL) {
    json_set(r->whole, "scenario", json_text(s->id));
    json_set(r->whole, "title", json_text(s->title));
    json_set(r->whole, "category", json_text(CATEGORY_NAMES[s->category]));
    json_set(r->whole, "fidelity", json_text(MODE_NAMES[s->mode]));
    json_set(r->whole, "seed", json_whole(s->seed));
    json_set(r->whole, "fingerprint", json_text(s->fingerprint));
    json_set(r->whole, "protocol", json_text("pudn v1, handshake PSW2"));
  }

  r->checks = json_set(r->whole, "checks", json_new(JSON_ARRAY));
  r->metrics = json_set(r->whole, "metrics", json_new(JSON_ARRAY));
  r->notes = json_set(r->whole, "limits", json_new(JSON_ARRAY));

  return r;
}

void result_free(lab_result *r) {
  if (r != NULL) {
    json_free(r->whole);
    lab_free(r);
  }
}

void result_metric(lab_result *r, const char *name, double value, const char *unit, evidence_kind evidence) {
  json *m = json_add(r->metrics, json_new(JSON_OBJECT));

  json_set(m, "name", json_text(name));
  json_set(m, "value", json_number(value));
  json_set(m, "unit", json_text(unit));
  json_set(m, "evidence", json_text(EVIDENCE_NAMES[evidence]));
}

int result_metric_get(const lab_result *r, const char *name, double *value) {
  for (const json *m = r->metrics->first; m != NULL; m = m->next) {
    if (strcmp(json_str(m, "name", ""), name) == 0) {
      *value = json_num(m, "value", NAN);

      return !isnan(*value);
    }
  }

  return 0;
}

void result_check(lab_result *r, const char *name, check_status status, evidence_kind evidence, const char *format, ...) {
  char detail[400];
  va_list args;

  va_start(args, format);
  (void)vsnprintf(detail, sizeof(detail), format, args);
  va_end(args);
  lab_clean(detail);

  json *c = json_add(r->checks, json_new(JSON_OBJECT));

  json_set(c, "name", json_text(name));
  json_set(c, "status", json_text(STATUS_NAMES[status]));
  json_set(c, "evidence", json_text(EVIDENCE_NAMES[evidence]));
  json_set(c, "detail", json_text(detail));
}

void result_note(lab_result *r, const char *format, ...) {
  char note[400];
  va_list args;

  va_start(args, format);
  (void)vsnprintf(note, sizeof(note), format, args);
  va_end(args);
  lab_clean(note);
  json_add(r->notes, json_text(note));
}

void result_set(lab_result *r, const char *name, json *value) { json_set(r->whole, name, value); }

json *result_table(lab_result *r, const char *title, const char *const *columns) {
  json *tables = (json *)(uintptr_t)json_get(r->whole, "tables");
  json *table = json_add(tables != NULL ? tables : json_set(r->whole, "tables", json_new(JSON_ARRAY)), json_new(JSON_OBJECT));
  json *names = json_new(JSON_ARRAY);

  for (; *columns != NULL; ++columns) {
    json_add(names, json_text(*columns));
  }

  json_set(table, "title", json_text(title));
  json_set(table, "columns", names);
  json_set(table, "rows", json_new(JSON_ARRAY));

  return table;
}

json *table_row(json *table) { return json_add((json *)(uintptr_t)json_get(table, "rows"), json_new(JSON_ARRAY)); }

void result_expect(lab_result *r, const lab_scenario *s, evidence_kind evidence) {
  for (uint32_t i = 0u; i < s->expect_count; ++i) {
    const lab_expect *e = &s->expects[i];
    char name[96];
    double value = 0.0;

    (void)lab_format(name, sizeof(name), "expect %s", e->metric);

    if (!result_metric_get(r, e->metric, &value)) {
      result_check(r, name, CHECK_INCONCLUSIVE, evidence, "nothing measured it");
    } else {
      int ok = value >= e->least && value <= e->most;
      char low[32] = "";
      char high[32] = "";

      if (e->least > -1e18) {
        (void)lab_format(low, sizeof(low), " at least %.6g", e->least);
      }

      if (e->most < 1e18) {
        (void)lab_format(high, sizeof(high), " at most %.6g", e->most);
      }

      result_check(r, name, ok ? CHECK_PASSED : CHECK_FAILED, evidence, "measured %.6g, wanted%s%s", value, low, high);
    }
  }
}

check_status result_verdict(const lab_result *r) {
  static const check_status ORDER[] = { CHECK_FAILED, CHECK_ENVIRONMENT, CHECK_INCONCLUSIVE, CHECK_NOT_EXECUTED };
  uint32_t seen[CHECK_COUNT] = { 0u };

  for (const json *c = r->checks->first; c != NULL; c = c->next) {
    for (uint32_t i = 0u; i < CHECK_COUNT; ++i) {
      seen[i] += strcmp(json_str(c, "status", ""), STATUS_NAMES[i]) == 0;
    }
  }

  for (uint32_t i = 0u; i < LAB_COUNT(ORDER); ++i) {
    if (seen[ORDER[i]] > 0u) {
      return ORDER[i];
    }
  }

  return seen[CHECK_PASSED] > 0u ? CHECK_PASSED : seen[CHECK_UNSUPPORTED] > 0u ? CHECK_UNSUPPORTED : CHECK_NOT_EXECUTED;
}

int result_exit(check_status verdict) {
  static const int EXITS[] = { [CHECK_PASSED] = 0, [CHECK_FAILED] = 1, [CHECK_INCONCLUSIVE] = 4, [CHECK_NOT_EXECUTED] = 5, [CHECK_UNSUPPORTED] = 77, [CHECK_ENVIRONMENT] = 3 };

  return EXITS[verdict];
}

const json *result_json(lab_result *r) {
  json_set(r->whole, "verdict", json_text(STATUS_NAMES[result_verdict(r)]));

  return r->whole;
}

/* Formats */

static void write_json(lab_text *out, const json *report) {
  json_write(out, report, 1);
  lab_puts(out, "\n");
}

/* A field that a spreadsheet would take for a formula gets a quote in front */
static void csv_field(lab_text *out, const char *text, int last) {
  lab_puts(out, "\"");

  if (text[0] == '=' || text[0] == '+' || text[0] == '@' || (text[0] == '-' && strspn(text, "-.0123456789e+") != strlen(text))) {
    lab_puts(out, "'");
  }

  for (const char *c = text; *c != '\0'; ++c) {
    lab_put(out, *c == '"' ? "\"\"" : c, *c == '"' ? 2u : 1u);
  }

  lab_puts(out, last ? "\"\n" : "\",");
}

static const char *value_text(const json *m, const char *key) {
  const json *v = json_get(m, key);

  return v != NULL && v->text != NULL ? v->text : v != NULL && v->kind == JSON_BOOL ? (v->yes ? "yes" : "no") : "";
}

static const char *cell_text(const json *cell) {
  static const char *const YES[] = { "no", "yes" };

  return cell->text != NULL ? cell->text : cell->kind == JSON_BOOL ? YES[cell->yes != 0] : "";
}

static void write_csv(lab_text *out, const json *report) {
  const char *id = json_str(report, "scenario", json_str(report, "report", ""));

  lab_puts(out, "scenario,kind,name,value,unit,evidence\n");

  for (uint32_t pass = 0u; pass < 2u; ++pass) {
    const json *list = json_get(report, pass == 0u ? "checks" : "metrics");

    for (const json *m = list != NULL ? list->first : NULL; m != NULL; m = m->next) {
      csv_field(out, id, 0);
      csv_field(out, pass == 0u ? "check" : "metric", 0);
      csv_field(out, value_text(m, "name"), 0);
      csv_field(out, value_text(m, pass == 0u ? "status" : "value"), 0);
      csv_field(out, value_text(m, "unit"), 0);
      csv_field(out, value_text(m, "evidence"), 1);
    }
  }

  /* A cell per line, named by its table, its row, and its column */
  const json *tables = json_get(report, "tables");

  for (const json *t = tables != NULL ? tables->first : NULL; t != NULL; t = t->next) {
    const json *rows = json_get(t, "rows");

    for (const json *row = rows != NULL ? rows->first : NULL; row != NULL; row = row->next) {
      const json *columns = json_get(t, "columns");
      const json *column = columns != NULL ? columns->first : NULL;

      for (const json *c = row->first; c != NULL && column != NULL; c = c->next, column = column->next) {
        char name[256];

        (void)lab_format(name, sizeof(name), "%.80s / %.80s / %.80s", json_str(t, "title", ""), row->first->text != NULL ? row->first->text : "", cell_text(column));
        csv_field(out, id, 0);
        csv_field(out, "table", 0);
        csv_field(out, name, 0);
        csv_field(out, cell_text(c), 0);
        csv_field(out, "", 0);
        csv_field(out, "", 1);
      }
    }
  }
}

/* Columns as wide as their widest cell */
static void text_table(lab_text *out, const json *table) {
  size_t widths[16] = { 0u };
  const json *columns = json_get(table, "columns");
  const json *rows = json_get(table, "rows");

  for (const json *line = columns; line != NULL; line = line == columns ? (rows != NULL ? rows->first : NULL) : line->next) {
    uint32_t i = 0u;

    for (const json *c = line->first; c != NULL && i < LAB_COUNT(widths); c = c->next, ++i) {
      widths[i] = strlen(cell_text(c)) > widths[i] ? strlen(cell_text(c)) : widths[i];
    }
  }

  lab_printf(out, "\n%s\n", json_str(table, "title", ""));

  for (const json *line = columns; line != NULL; line = line == columns ? (rows != NULL ? rows->first : NULL) : line->next) {
    uint32_t i = 0u;

    for (const json *c = line->first; c != NULL && i < LAB_COUNT(widths); c = c->next, ++i) {
      lab_printf(out, "  %-*s", (int)widths[i], cell_text(c));
    }

    lab_puts(out, "\n");
  }
}

static const char *const HEAD_FIELDS[] = { "scenario", "title", "verdict", "fidelity", "category", "seed", "fingerprint", "trace", "laboratory", "protocol", "time" };

static void write_text(lab_text *out, const json *report) {
  for (uint32_t i = 0u; i < LAB_COUNT(HEAD_FIELDS); ++i) {
    if (value_text(report, HEAD_FIELDS[i])[0] != '\0') {
      lab_printf(out, "%-12s %s\n", HEAD_FIELDS[i], value_text(report, HEAD_FIELDS[i]));
    }
  }

  const json *checks = json_get(report, "checks");

  for (const json *c = checks != NULL ? checks->first : NULL; c != NULL; c = c->next) {
    lab_printf(out, "\n  %-17s %s\n%20s%s (%s)", value_text(c, "status"), value_text(c, "name"), "", value_text(c, "detail"), value_text(c, "evidence"));
  }

  lab_puts(out, "\n\n");

  const json *metrics = json_get(report, "metrics");

  for (const json *m = metrics != NULL ? metrics->first : NULL; m != NULL; m = m->next) {
    lab_printf(out, "  %-38s %14s %s\n", value_text(m, "name"), value_text(m, "value"), value_text(m, "unit"));
  }

  const json *tables = json_get(report, "tables");

  for (const json *t = tables != NULL ? tables->first : NULL; t != NULL; t = t->next) {
    text_table(out, t);
  }

  const json *limits = json_get(report, "limits");

  for (const json *l = limits != NULL ? limits->first : NULL; l != NULL; l = l->next) {
    lab_printf(out, "%s  %s\n", l == limits->first ? "\nNot shown by this experiment\n" : "", l->text);
  }
}

static void cell(lab_text *out, const char *text) {
  lab_puts(out, " ");

  for (const char *c = text; *c != '\0'; ++c) {
    if (strchr("|<>*_[]\\", *c) != NULL || *c == 96) {
      lab_puts(out, "\\");
    }

    lab_put(out, c, 1u);
  }

  lab_puts(out, " |");
}

static void markdown_table(lab_text *out, const json *list, const char *title, const char *const *columns) {
  if (list == NULL || list->first == NULL) {
    return;
  }

  lab_printf(out, "\n## %s\n\n|", title);

  for (const char *const *c = columns; *c != NULL; ++c) {
    cell(out, *c);
  }

  lab_puts(out, "\n|");

  for (const char *const *c = columns; *c != NULL; ++c) {
    lab_puts(out, " --- |");
  }

  for (const json *m = list->first; m != NULL; m = m->next) {
    lab_puts(out, "\n|");

    for (const char *const *c = columns; *c != NULL; ++c) {
      cell(out, value_text(m, *c));
    }
  }

  lab_puts(out, "\n");
}

static void markdown_free_table(lab_text *out, const json *table) {
  const json *columns = json_get(table, "columns");
  const json *rows = json_get(table, "rows");

  lab_printf(out, "\n## %s\n\n|", json_str(table, "title", ""));

  for (const json *c = columns != NULL ? columns->first : NULL; c != NULL; c = c->next) {
    cell(out, cell_text(c));
  }

  lab_puts(out, "\n|");

  for (const json *c = columns != NULL ? columns->first : NULL; c != NULL; c = c->next) {
    lab_puts(out, " --- |");
  }

  for (const json *row = rows != NULL ? rows->first : NULL; row != NULL; row = row->next) {
    lab_puts(out, "\n|");

    for (const json *c = row->first; c != NULL; c = c->next) {
      cell(out, cell_text(c));
    }
  }

  lab_puts(out, "\n");
}

static void write_markdown(lab_text *out, const json *report) {
  static const char *const CHECKS[] = { "name", "status", "detail", "evidence", NULL };
  static const char *const METRICS[] = { "name", "value", "unit", "evidence", NULL };

  lab_printf(out, "# Report on %s\n\n|", json_str(report, "scenario", json_str(report, "report", "")));
  cell(out, "field");
  cell(out, "value");
  lab_puts(out, "\n| --- | --- |");

  for (uint32_t i = 0u; i < LAB_COUNT(HEAD_FIELDS); ++i) {
    if (value_text(report, HEAD_FIELDS[i])[0] != '\0') {
      lab_puts(out, "\n|");
      cell(out, HEAD_FIELDS[i]);
      cell(out, value_text(report, HEAD_FIELDS[i]));
    }
  }

  lab_puts(out, "\n");
  markdown_table(out, json_get(report, "checks"), "Checks", CHECKS);
  markdown_table(out, json_get(report, "metrics"), "Measurements", METRICS);

  const json *tables = json_get(report, "tables");

  for (const json *t = tables != NULL ? tables->first : NULL; t != NULL; t = t->next) {
    markdown_free_table(out, t);
  }

  const json *limits = json_get(report, "limits");

  for (const json *l = limits != NULL ? limits->first : NULL; l != NULL; l = l->next) {
    lab_printf(out, "%s%s\n", l == limits->first ? "\n## Not shown by this experiment\n\n" : "\n", l->text);
  }
}

static const struct { const char *name; const char *file; report_writer write; } WRITERS[] = {
  { "json", "report.json", write_json }, { "csv", "report.csv", write_csv }, { "text", "report.txt", write_text }, { "markdown", "report.md", write_markdown }
};
const char *const REPORT_FORMATS[] = { "json", "csv", "text", "markdown", NULL };

report_writer report_make(const char *format) {
  for (uint32_t i = 0u; i < LAB_COUNT(WRITERS); ++i) {
    if (strcmp(WRITERS[i].name, format) == 0) {
      return WRITERS[i].write;
    }
  }

  return NULL;
}

int report_save(const json *report, const char *folder) {
  int rc = lab_make_folder(folder);

  for (uint32_t i = 0u; rc == 0 && i < LAB_COUNT(WRITERS); ++i) {
    char path[LAB_PATH_BYTES];
    lab_text out = { NULL, 0u, 0u };

    WRITERS[i].write(&out, report);
    lab_join(path, folder, WRITERS[i].file);
    rc = lab_write_file(path, out.data, out.len, 0600u);
    lab_text_free(&out);
  }

  return rc;
}

static int by_value(const void *a, const void *b) {
  double x = *(const double *)a;
  double y = *(const double *)b;

  return x < y ? -1 : x > y;
}

lab_summary summary_of(double *values, uint32_t count) {
  lab_summary s = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, count };

  if (count == 0u) {
    return s;
  }

  qsort(values, count, sizeof(*values), by_value);

  for (uint32_t i = 0u; i < count; ++i) {
    s.mean += values[i] / count;
  }

  for (uint32_t i = 0u; i < count; ++i) {
    s.deviation += (values[i] - s.mean) * (values[i] - s.mean);
  }

  s.deviation = count > 1u ? sqrt(s.deviation / (count - 1u)) : 0.0;
  s.least = values[0];
  s.most = values[count - 1u];
  s.median = count % 2u == 1u ? values[count / 2u] : (values[count / 2u - 1u] + values[count / 2u]) / 2.0;
  s.p95 = values[(uint32_t)ceil(0.95 * count) - 1u];

  return s;
}

json *summary_json(const lab_summary *s) {
  json *out = json_new(JSON_OBJECT);

  json_set(out, "repetitions", json_whole(s->count));
  json_set(out, "mean", json_number(s->mean));
  json_set(out, "median", json_number(s->median));
  json_set(out, "least", json_number(s->least));
  json_set(out, "most", json_number(s->most));
  json_set(out, "deviation", json_number(s->deviation));
  json_set(out, "p95", json_number(s->p95));

  return out;
}
