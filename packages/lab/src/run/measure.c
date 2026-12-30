/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Many experiments at once: repeated for their spread, repeated with another
 * implementation in the same places, and repeated under growing load.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "run.h"

#define REPEATS_MOST 1000u
#define METRICS_MOST 96u
#define NORMAL_95 1.96

typedef struct {
  char name[LAB_NAME_BYTES];
  char unit[24];
  double values[REPEATS_MOST];
  uint32_t count;
} series;

typedef struct {
  series all[METRICS_MOST];
  uint32_t count;
  uint32_t verdicts[CHECK_COUNT];
} sample;

static void collect(sample *s, const json *report) {
  const json *metrics = json_get(report, "metrics");

  for (const json *m = metrics != NULL ? metrics->first : NULL; m != NULL; m = m->next) {
    const char *name = json_str(m, "name", "");
    double value = json_num(m, "value", NAN);
    uint32_t i = 0u;

    while (i < s->count && strcmp(s->all[i].name, name) != 0) {
      ++i;
    }

    if (i == s->count && s->count < METRICS_MOST) {
      (void)lab_format(s->all[i].name, sizeof(s->all[i].name), "%s", name);
      (void)lab_format(s->all[i].unit, sizeof(s->all[i].unit), "%.23s", json_str(m, "unit", ""));
      s->count++;
    }

    if (i < s->count && !isnan(value) && s->all[i].count < REPEATS_MOST) {
      s->all[i].values[s->all[i].count++] = value;
    }
  }
}

static const series *series_of(const sample *s, const char *name) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    if (strcmp(s->all[i].name, name) == 0) {
      return &s->all[i];
    }
  }

  return NULL;
}

static void number_cell(json *row, double value) {
  char text[32];

  (void)lab_format(text, sizeof(text), "%.6g", value);
  json_add(row, json_text(text));
}

/* Which places hold a program that an implementation can take: all that do not run the model */
static int put_implementation(json *document, const char *name) {
  const json *groups = json_get(document, "participants");
  uint32_t number = 0u;
  uint32_t changed = 0u;
  char why[256];

  for (const json *g = groups != NULL ? groups->first : NULL; g != NULL; g = g->next, ++number) {
    if (strcmp(json_str(g, "implementation", "model"), "model") != 0) {
      char place[64];

      (void)lab_format(place, sizeof(place), "participants.%u.implementation", number);
      changed += scenario_change(document, place, name, why) == 0;
    }
  }

  return changed > 0u;
}

static sample *repeat(const benchmark_plan *plan, const char *implementation, const run_options *options, lab_result *r) {
  sample *s = (sample *)lab_alloc(1u, sizeof(*s));
  char why[256] = "";

  for (uint32_t i = 0u; i < plan->repeats && !platform_cancelled(); ++i) {
    json *document = scenario_join(plan->path, why);
    run_outcome out;
    char seed[32];

    if (document == NULL || (implementation != NULL && !put_implementation(document, implementation))) {
      json_free(document);
      result_check(r, implementation != NULL ? implementation : "scenario", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%s",
                   why[0] != '\0' ? why : "no participant of this scenario runs a program that could be exchanged");

      return s;
    }

    /* The first implementation and the second get the same seeds, so that only the program differs */
    (void)lab_format(seed, sizeof(seed), "%.0f", json_num(document, "seed", 1.0) + i);
    (void)scenario_change(document, "seed", seed, why);
    experiment_run(document, plan->path, options, &out);
    s->verdicts[out.verdict]++;

    if (out.verdict == CHECK_PASSED) {
      collect(s, out.report);
    } else {
      result_check(r, implementation != NULL ? implementation : "repetition", out.verdict, EVIDENCE_UNVERIFIED, "repetition %u: see %.200s", i + 1u, out.folder);
    }

    json_free(out.report);
  }

  return s;
}

static void tell_sample(sample *s, const char *title, lab_result *r) {
  static const char *const COLUMNS[] = { "measurement", "unit", "median", "mean", "least", "most", "deviation", "p95", "repetitions", NULL };
  json *table = result_table(r, title, COLUMNS);

  for (uint32_t i = 0u; i < s->count; ++i) {
    lab_summary sum = summary_of(s->all[i].values, s->all[i].count);
    json *row = table_row(table);

    json_add(row, json_text(s->all[i].name));
    json_add(row, json_text(s->all[i].unit));
    number_cell(row, sum.median);
    number_cell(row, sum.mean);
    number_cell(row, sum.least);
    number_cell(row, sum.most);
    number_cell(row, sum.deviation);
    number_cell(row, sum.p95);
    json_add(row, json_whole(sum.count));
  }
}

/* Differences count only when they are larger than what chance alone would do */
static void tell_difference(sample *one, sample *two, const char *title, lab_result *r) {
  static const char *const COLUMNS[] = { "measurement", "difference of the means", "ratio", "95% from", "to", "beyond chance", NULL };
  json *table = result_table(r, title, COLUMNS);

  for (uint32_t i = 0u; i < one->count; ++i) {
    const series *other = series_of(two, one->all[i].name);

    if (other == NULL || other->count < 2u || one->all[i].count < 2u) {
      continue;
    }

    lab_summary a = summary_of(one->all[i].values, one->all[i].count);
    lab_summary b = summary_of((double *)(uintptr_t)other->values, other->count);
    double spread = NORMAL_95 * sqrt(a.deviation * a.deviation / a.count + b.deviation * b.deviation / b.count);
    double difference = b.mean - a.mean;
    json *row = table_row(table);

    json_add(row, json_text(one->all[i].name));
    number_cell(row, difference);
    number_cell(row, a.mean != 0.0 ? b.mean / a.mean : 0.0);
    number_cell(row, difference - spread);
    number_cell(row, difference + spread);
    json_add(row, json_yes(fabs(difference) > spread));
  }
}

void benchmark_run(const benchmark_plan *plan, const run_options *options, lab_result *r) {
  sample *samples[LAB_COUNT(plan->implementations)] = { NULL };
  uint32_t count = plan->implementation_count > 0u ? plan->implementation_count : 1u;
  char why[256] = "";
  lab_scenario *s = scenario_load(plan->path, why);

  if (s == NULL || plan->repeats == 0u || plan->repeats > REPEATS_MOST) {
    result_check(r, "scenario validation", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%s", s == NULL ? why : "the repetitions must be from 1 to 1000");
    scenario_free(s);

    return;
  }

  evidence_kind how = s->mode == MODE_LOGICAL ? EVIDENCE_SIMULATED : s->mode == MODE_NETWORK ? EVIDENCE_NETWORK : EVIDENCE_PROCESS;

  result_set(r, "scenario", json_text(s->id));
  result_set(r, "title", json_text(s->title));
  result_set(r, "fidelity", json_text(MODE_NAMES[s->mode]));
  result_set(r, "configuration", json_clone(s->source));
  result_set(r, "environment", environment_json(options));

  for (uint32_t i = 0u; i < count; ++i) {
    const char *name = plan->implementation_count > 0u ? plan->implementations[i] : NULL;
    char title[128];

    samples[i] = repeat(plan, name, options, r);
    (void)lab_format(title, sizeof(title), "Measurements%s%s", name != NULL ? " of " : "", name != NULL ? name : "");
    tell_sample(samples[i], title, r);

    if (samples[i]->verdicts[CHECK_PASSED] == plan->repeats) {
      result_check(r, name != NULL ? name : "repetitions", CHECK_PASSED, how, "all %u repetitions passed", plan->repeats);
    }

    if (platform_cancelled()) {
      result_check(r, "repetitions", CHECK_NOT_EXECUTED, how, "somebody stopped it");
    }

    if (i > 0u) {
      (void)lab_format(title, sizeof(title), "%s against %s", plan->implementations[i], plan->implementations[0]);
      tell_difference(samples[0], samples[i], title, r);
    }
  }

  for (uint32_t i = 0u; i < count; ++i) {
    lab_free(samples[i]);
  }

  if (plan->repeats < 10u) {
    result_note(r, "Fewer than ten repetitions say little about the spread.");
  }

  result_note(r, "Measured on one computer under the conditions of the scenario. It does not stand for the Internet, nor for other computers.");
  scenario_free(s);
}

/* Growing load */

typedef struct {
  const char *name;
  const char *about;
  const char *place;             /* G stands for the first group that downloads, R for the first of relays */
  const char *values;
} dimension_kind;

static const dimension_kind DIMENSIONS[] = {
  { "peers", "participants that download", "participants.G.count", "10,50,100,500,1000,5000" },
  { "connections", "connections of each downloader", "limits.connections", "1,2,4,8,16,32,64" },
  { "requests", "requests under way on a connection", "limits.window", "1,4,16,64,256" },
  { "size", "bytes of the object", "object.size", "65536,1048576,16777216,67108864" },
  { "blocks", "bytes of a block", "object.blockSize", "4096,16384,65536,262144" },
  { "latency", "milliseconds one way", "links.*.with.latencyMs", "0,20,100,300,600" },
  { "bandwidth", "bytes per second of a line", "links.*.with.bandwidth", "100000000,10000000,1000000,250000" },
  { "loss", "share of packets lost", "links.*.with.loss", "0,0.01,0.05,0.1" },
  { "storage", "bytes a downloader can keep", "participants.G.storage.capacity", "1000000000,100000000,10000000" },
  { "relays", "relays", "participants.R.count", "1,2,4,8" },
  { "churn", "share of downloaders that crash every two seconds", "faults.0.share", "0.01,0.05,0.1,0.25" }
};
const char *const STRESS_NAMES[] = { "peers", "connections", "requests", "size", "blocks", "latency", "bandwidth", "loss", "storage", "relays", "churn", NULL };

static const dimension_kind *dimension_make(const char *name) {
  for (uint32_t i = 0u; i < LAB_COUNT(DIMENSIONS); ++i) {
    if (strcmp(DIMENSIONS[i].name, name) == 0) {
      return &DIMENSIONS[i];
    }
  }

  return NULL;
}

/* Turns the letter of a place into the number of the group. Any other place is used as it is. */
static int find_place(const lab_scenario *s, const char *pattern, char out[128]) {
  const char *letter = strstr(pattern, ".G.");
  int relay = letter == NULL && (letter = strstr(pattern, ".R.")) != NULL;

  if (letter == NULL) {
    return lab_format(out, 128u, "%s", pattern) ? 0 : -1;
  }

  for (uint32_t g = 0u; g < s->group_count; ++g) {
    if (relay ? HAS_ROLE(s->groups[g].roles, ROLE_RELAY) : (s->groups[g].roles & ROLES_FETCHING) != 0u) {
      return lab_format(out, 128u, "%.*s.%u.%s", (int)(letter - pattern), pattern, g, letter + 3) ? 0 : -1;
    }
  }

  return -1;
}

static json *prepare_point(const char *path, const lab_scenario *s, const dimension_kind *d, const char *place, const char *value, char why[256]) {
  json *document = scenario_join(path, why);

  if (document == NULL) {
    return NULL;
  }

  if (json_get(document, "links") == NULL) {
    (void)scenario_change(document, "links", "[{}]", why);
  }

  /* What a scenario expects counts its own participants */
  if (d != NULL && strcmp(d->name, "peers") == 0) {
    (void)scenario_change(document, "expect", "[]", why);
  }

  if (d != NULL && strcmp(d->name, "churn") == 0) {
    char fault[256];
    const char *group = "";

    for (uint32_t g = 0u; g < s->group_count && group[0] == '\0'; ++g) {
      group = (s->groups[g].roles & ROLES_FETCHING) != 0u ? s->groups[g].name : "";
    }

    (void)lab_format(fault, sizeof(fault), "[{\"action\":\"crash\",\"group\":\"%s\",\"share\":0.1,\"atMs\":1000,\"everyMs\":2000,\"untilMs\":20000,\"forMs\":1000}]", group);
    (void)scenario_change(document, "faults", fault, why);
  }

  if (scenario_change(document, place, value, why) != 0) {
    json_free(document);

    return NULL;
  }

  return document;
}

static double metric_of(const json *report, const char *name) {
  const json *metrics = json_get(report, "metrics");

  for (const json *m = metrics != NULL ? metrics->first : NULL; m != NULL; m = m->next) {
    if (strcmp(json_str(m, "name", ""), name) == 0) {
      return json_num(m, "value", 0.0);
    }
  }

  return 0.0;
}

static void one_dimension(const char *path, const lab_scenario *s, const char *name, const char *values, const run_options *options, lab_result *r) {
  static const char *const COLUMNS[] = { "value", "verdict", "duration", "failed transfers", "bytes sent", "memory of programs", "wall time", NULL };
  const dimension_kind *d = dimension_make(name);
  evidence_kind how = s->mode == MODE_LOGICAL ? EVIDENCE_SIMULATED : EVIDENCE_PROCESS;
  char place[128];
  char title[256];
  char *list = lab_copy(values != NULL ? values : d != NULL ? d->values : "");
  uint32_t passed = 0u;
  uint32_t tried = 0u;
  char first_bad[64] = "";

  if (list[0] == '\0' || find_place(s, d != NULL ? d->place : name, place) != 0) {
    result_check(r, name, CHECK_UNSUPPORTED, how, list[0] == '\0' ? "a place needs --values" : "no participant of this scenario has such a role");
    lab_free(list);

    return;
  }

  (void)lab_format(title, sizeof(title), "%.60s: %.150s", name, d != NULL ? d->about : place);

  json *table = result_table(r, title, COLUMNS);
  char *rest = list;

  while (rest != NULL && !platform_cancelled()) {
    char *value = rest;
    char *comma = strchr(rest, ',');
    char why[256] = "";
    char took[32];
    run_outcome out;

    if (comma != NULL) {
      *comma = '\0';
    }

    rest = comma != NULL ? comma + 1 : NULL;

    json *document = prepare_point(path, s, d, place, value, why);

    if (document == NULL) {
      result_check(r, name, CHECK_ENVIRONMENT, how, "%s", why);
      break;
    }

    uint64_t begun = lab_now_us();

    experiment_run(document, path, options, &out);

    json *row = table_row(table);

    json_add(row, json_text(value));
    json_add(row, json_text(STATUS_NAMES[out.verdict]));
    number_cell(row, metric_of(out.report, "sim_transfer_duration"));
    number_cell(row, metric_of(out.report, "sim_transfer_failed_total"));
    number_cell(row, metric_of(out.report, "sim_network_bytes_sent"));
    number_cell(row, metric_of(out.report, "sim_process_memory_usage"));
    (void)lab_format(took, sizeof(took), "%.2f s", (double)(lab_now_us() - begun) / 1e6);
    json_add(row, json_text(took));
    json_free(out.report);
    ++tried;

    if (out.verdict == CHECK_PASSED) {
      ++passed;
    } else if (first_bad[0] == '\0') {
      (void)lab_format(first_bad, sizeof(first_bad), "%.63s", value);
    }
  }

  if (tried > 0u) {
    result_check(r, name, passed == tried ? CHECK_PASSED : platform_cancelled() ? CHECK_NOT_EXECUTED : CHECK_FAILED, how, "%u of %u loads passed%s%s", passed, tried,
                 first_bad[0] != '\0' ? "; the first that did not was " : "", first_bad);
  }

  lab_free(list);
}

void stress_run(const char *path, const char *dimension, const char *values, const run_options *options, lab_result *r) {
  char why[256] = "";
  json *document = scenario_join(path, why);

  for (uint32_t i = 0u; document != NULL && i < options->change_count; ++i) {
    if (scenario_change(document, options->places[i], options->values[i], why) != 0) {
      json_free(document);
      document = NULL;
    }
  }

  lab_scenario *s = document != NULL ? scenario_from(document, why) : NULL;

  if (s == NULL) {
    result_check(r, "scenario validation", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%s", why);

    return;
  }

  result_set(r, "scenario", json_text(s->id));
  result_set(r, "title", json_text(s->title));
  result_set(r, "fidelity", json_text(MODE_NAMES[s->mode]));
  result_set(r, "environment", environment_json(options));

  if (dimension != NULL) {
    one_dimension(path, s, dimension, values, options, r);
  }

  for (uint32_t i = 0u; dimension == NULL && STRESS_NAMES[i] != NULL && !platform_cancelled(); ++i) {
    one_dimension(path, s, STRESS_NAMES[i], NULL, options, r);
  }

  if (platform_cancelled()) {
    result_check(r, "stress", CHECK_NOT_EXECUTED, EVIDENCE_UNVERIFIED, "somebody stopped it");
  }

  result_note(r, "These loads are aims of a test on this computer, not a promise of what PUDN carries elsewhere.");
  scenario_free(s);
}
