/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Conformance: what every implementation must do, asked of each alone and of
 * every pair. The laboratory's own participant, written apart from all of them,
 * takes part as one more.
 */
#include <stdlib.h>
#include <string.h>

#include "digest.h"
#include "run.h"

#define MODEL "model"
#define SIDES_MOST 8u
#define HOW EVIDENCE_PROCESS

typedef enum { ASK_VECTORS, ASK_PAIR, ASK_SERVER, ASK_CLIENT } asked_kind;

typedef struct {
  const char *name;
  const char *about;
  asked_kind asked;
  uint32_t size;
  uint32_t block;
  const char *more;              /* Further members of the scenario */
  const char *attack;            /* or the attack that asks */
} conformance_test;

#define SLOW_LINE "\"links\":[{\"with\":{\"bandwidth\":1500000,\"latencyMs\":5}}]"

static const conformance_test TESTS[] = {
  { "serialization", "messages, links and descriptors as published", ASK_VECTORS, 0u, 0u, NULL, NULL },
  { "transfer", "a whole object", ASK_PAIR, 700001u, 65536u, NULL, NULL },
  { "one-byte", "the smallest object", ASK_PAIR, 1u, 65536u, NULL, NULL },
  { "exact-blocks", "an object that ends with a full block", ASK_PAIR, 262144u, 65536u, NULL, NULL },
  { "resume", "a downloader that crashes goes on where it was", ASK_PAIR, 2000000u, 65536u,
    SLOW_LINE ",\"faults\":[{\"action\":\"crash\",\"group\":\"client\",\"count\":1,\"atMs\":900,\"forMs\":300}]", NULL },
  { "reconnection", "a line that is gone for a while", ASK_PAIR, 2000000u, 65536u,
    SLOW_LINE ",\"faults\":[{\"action\":\"partition\",\"sides\":[[\"server\"],[\"client\"]],\"atMs\":700,\"forMs\":700}]", NULL },
  { "cancellation", "one downloader leaves, another goes on", ASK_PAIR, 2000000u, 65536u,
    SLOW_LINE ",\"faults\":[{\"action\":\"remove\",\"group\":\"client\",\"count\":1,\"atMs\":600}]", NULL },
  { "version", "other versions are refused", ASK_SERVER, 0u, 0u, NULL, "old-version" },
  { "authentication", "nobody gets in without the link", ASK_SERVER, 0u, 0u, NULL, "bad-proof" },
  { "weak-key", "a key that everybody could guess is refused", ASK_SERVER, 0u, 0u, NULL, "zero-key" },
  { "replay", "a recorded session is worth nothing", ASK_SERVER, 0u, 0u, NULL, "replayed-session" },
  { "seal", "a frame that was changed ends the session", ASK_SERVER, 0u, 0u, NULL, "bad-tag" },
  { "flags", "flags that nobody defined are refused", ASK_SERVER, 0u, 0u, NULL, "unknown-flags" },
  { "errors", "broken messages do no harm", ASK_SERVER, 0u, 0u, NULL, "strange-messages" },
  { "integrity", "forged blocks are never kept", ASK_CLIENT, 0u, 0u, NULL, "forged-blocks" },
  { "descriptor", "a description of something else is refused", ASK_CLIENT, 0u, 0u, NULL, "wrong-descriptor" },
  { "invitation", "nobody gives without the code", ASK_SERVER, 0u, 0u, NULL, "drop-other-code" },
  { "commitment", "a number that was not promised ends the conversation", ASK_SERVER, 0u, 0u, NULL, "drop-false-number" },
  { "agreement", "only what was agreed to is taken", ASK_SERVER, 0u, 0u, NULL, "drop-other-link" },
  { "membership", "no device takes the place of another", ASK_SERVER, 0u, 0u, NULL, "circle-taken-place" }
};
const char *const CONFORMANCE_NAMES[] = {
  "serialization", "transfer", "one-byte", "exact-blocks", "resume", "reconnection", "cancellation", "version", "authentication", "weak-key", "replay", "seal", "flags", "errors",
  "integrity", "descriptor", "invitation", "commitment", "agreement", "membership", NULL
};

typedef struct {
  const char *const *names;
  uint32_t count;
  int serves[SIDES_MOST];
  int fetches[SIDES_MOST];
  uint64_t seed;
  const run_options *options;
  lab_result *result;
  check_status cells[SIDES_MOST][SIDES_MOST];
} suite;

static void said(suite *s, const conformance_test *t, const char *who, check_status status, const char *detail) {
  char name[200];

  (void)lab_format(name, sizeof(name), "%s: %.120s", t->name, who);
  result_check(s->result, name, status, HOW, "%s: %s", t->about, detail);
}

/* What went wrong first, or the first of what went well */
static const char *reason_of(const json *report) {
  const json *checks = json_get(report, "checks");
  const char *verdict = json_str(report, "verdict", "");

  for (const json *c = checks != NULL ? checks->first : NULL; c != NULL; c = c->next) {
    if (strcmp(json_str(c, "status", ""), verdict) == 0) {
      return json_str(c, "detail", "");
    }
  }

  return "";
}

static void ask_pair(suite *s, const conformance_test *t, uint32_t server, uint32_t client) {
  const char *one = s->names[server];
  const char *two = s->names[client];
  int model_serves = strcmp(one, MODEL) == 0;
  int model_fetches = strcmp(two, MODEL) == 0;
  char who[160];
  char why[256] = "";
  lab_text text = { NULL, 0u, 0u };
  run_outcome out;

  if (model_serves && model_fetches) {
    return;
  }

  (void)lab_format(who, sizeof(who), "%s to %s", one, two);

  if (!s->serves[server] || !s->fetches[client]) {
    said(s, t, who, CHECK_UNSUPPORTED, "one of them has no command for its side");

    return;
  }

  lab_printf(&text,
             "{\"schema\":1,\"id\":\"conformance-%s\",\"title\":\"%s\",\"category\":\"interoperability\",\"mode\":\"%s\",\"seed\":%llu,\"timeoutMs\":30000,"
             "\"object\":{\"size\":%u,\"blockSize\":%u},\"participants\":[{\"group\":\"server\",\"implementation\":\"%s\",\"roles\":[\"producer\"]},"
             "{\"group\":\"client\",\"implementation\":\"%s\",\"roles\":[\"consumer\"],\"count\":%u}],"
             "\"invariants\":[\"verified-only\",\"identity\",\"authorized\",\"recovers\",\"stays-alive\",\"within-limits\",\"leaves-nothing\"]%s%s}",
             t->name, t->about, model_serves || model_fetches ? "mixed" : "process", (unsigned long long)s->seed, t->size, t->block, one, two,
             strcmp(t->name, "cancellation") == 0 ? 2u : 1u, t->more != NULL ? "," : "", t->more != NULL ? t->more : "");

  json *document = json_read(text.data, text.len, why);

  lab_text_free(&text);

  if (document == NULL) {
    said(s, t, who, CHECK_ENVIRONMENT, why);

    return;
  }

  experiment_run(document, t->name, s->options, &out);
  said(s, t, who, out.verdict, reason_of(out.report));

  if (out.verdict != CHECK_PASSED && (s->cells[server][client] == CHECK_PASSED || out.verdict == CHECK_FAILED)) {
    s->cells[server][client] = out.verdict;
  }

  json_free(out.report);
}

static void ask_alone(suite *s, const conformance_test *t, uint32_t which) {
  const char *name = s->names[which];
  char folder[LAB_PATH_BYTES] = "";
  char leaf[128];
  char why[256] = "";
  real_options real = s->options->real;

  if (strcmp(name, MODEL) == 0) {
    return;
  }

  if (t->asked == ASK_SERVER ? !s->serves[which] : !s->fetches[which]) {
    said(s, t, name, CHECK_UNSUPPORTED, "it has no command for this side");

    return;
  }

  (void)lab_format(leaf, sizeof(leaf), "conformance-%s-%s", t->name, name);

  if (workspace_run(s->options->workspace, leaf, folder, why) != 0) {
    said(s, t, name, CHECK_ENVIRONMENT, why);

    return;
  }

  lab_result *r = result_new(NULL, "security");

  real.folder = folder;
  attacks_run(&real, name, t->attack, s->seed, r);

  check_status verdict = result_verdict(r);
  const json *report = result_json(r);

  said(s, t, name, verdict, reason_of(report));
  (void)report_save(report, folder);

  /* It counts for every pair in which it takes this side */
  for (uint32_t i = 0u; verdict == CHECK_FAILED && i < s->count; ++i) {
    s->cells[t->asked == ASK_SERVER ? which : i][t->asked == ASK_SERVER ? i : which] = CHECK_FAILED;
  }

  result_free(r);
}

typedef struct {
  uint32_t fits;
  uint32_t wrong;
  uint32_t open;
  char first[160];
} vector_counts;

static void count_vector(void *context, const char *name, int status, const char *detail) {
  vector_counts *n = (vector_counts *)context;

  n->fits += status == 1;
  n->open += status < 0;

  if (status == 0 && n->wrong++ == 0u) {
    (void)lab_format(n->first, sizeof(n->first), "%.60s: %.90s", name, detail);
  }
}

static void ask_vectors(suite *s, const conformance_test *t) {
  char path[LAB_PATH_BYTES];
  char why[160] = "";
  char detail[256];
  vector_counts n = { 0u, 0u, 0u, "" };

  lab_join(path, s->options->real.adapters, "../../conformance/vectors.json");

  if (vectors_check(path, count_vector, &n, why) != 0) {
    said(s, t, MODEL, CHECK_ENVIRONMENT, why);

    return;
  }

  (void)lab_format(detail, sizeof(detail), "%u of the published examples fit, %u do not, %u are for others to judge%s%s", n.fits, n.wrong, n.open, n.wrong > 0u ? "; " : "", n.first);
  said(s, t, MODEL, n.wrong == 0u && n.fits > 0u ? CHECK_PASSED : CHECK_FAILED, detail);
}

static void look_at_sides(suite *s) {
  json *versions = json_new(JSON_ARRAY);

  for (uint32_t i = 0u; i < s->count; ++i) {
    char why[256] = "";
    char digest[65] = "";

    if (strcmp(s->names[i], MODEL) == 0) {
      s->serves[i] = 1;
      s->fetches[i] = 1;
      continue;
    }

    lab_adapter *a = adapter_load(&s->options->real, s->names[i], why);

    if (a == NULL) {
      result_check(s->result, s->names[i], CHECK_ENVIRONMENT, HOW, "%s", why);
      continue;
    }

    json *one = json_add(versions, json_new(JSON_OBJECT));

    s->serves[i] = adapter_can(a, COMMAND_SHARE);
    s->fetches[i] = adapter_can(a, COMMAND_FETCH);
    json_set(one, "name", json_text(s->names[i]));
    json_set(one, "about", json_text(json_str(a->document, "about", "")));
    json_set(one, "program", json_text(sha256_file(a->program, digest) == 0 ? digest : "unreadable"));
    adapter_free(a);
  }

  result_set(s->result, "implementations", versions);
}

static void tell_matrix(suite *s) {
  const char *columns[SIDES_MOST + 2u] = { "serves, against downloads" };

  for (uint32_t i = 0u; i < s->count; ++i) {
    columns[i + 1u] = s->names[i];
  }

  json *table = result_table(s->result, "Compatibility", columns);

  for (uint32_t i = 0u; i < s->count; ++i) {
    json *row = table_row(table);

    json_add(row, json_text(s->names[i]));

    for (uint32_t k = 0u; k < s->count; ++k) {
      int both_model = strcmp(s->names[i], MODEL) == 0 && strcmp(s->names[k], MODEL) == 0;

      json_add(row, json_text(both_model ? "itself" : !s->serves[i] || !s->fetches[k] ? STATUS_NAMES[CHECK_UNSUPPORTED] : STATUS_NAMES[s->cells[i][k]]));
    }
  }
}

void conformance_run(const char *const *implementations, uint32_t count, const char *only, uint64_t seed, const run_options *options, lab_result *r) {
  suite s = { .names = implementations, .count = count < SIDES_MOST ? count : SIDES_MOST, .seed = seed, .options = options, .result = r };
  uint32_t ran = 0u;

  result_set(r, "suite", json_text("PUDN conformance 1"));
  result_set(r, "protocol", json_text("pudn v1, handshake PSW2"));
  result_set(r, "environment", environment_json(options));
  look_at_sides(&s);

  for (uint32_t i = 0u; i < LAB_COUNT(TESTS); ++i) {
    const conformance_test *t = &TESTS[i];

    if (only != NULL && strcmp(only, t->name) != 0) {
      continue;
    }

    ++ran;

    if (t->asked == ASK_VECTORS) {
      ask_vectors(&s, t);
    }

    for (uint32_t a = 0u; t->asked != ASK_VECTORS && a < s.count && !platform_cancelled(); ++a) {
      if (t->asked != ASK_PAIR) {
        ask_alone(&s, t, a);
      }

      for (uint32_t b = 0u; t->asked == ASK_PAIR && b < s.count && !platform_cancelled(); ++b) {
        ask_pair(&s, t, a, b);
      }
    }
  }

  if (platform_cancelled() || ran == 0u) {
    result_check(r, "suite", ran == 0u ? CHECK_ENVIRONMENT : CHECK_NOT_EXECUTED, HOW, ran == 0u ? "there is no such test" : "somebody stopped it");
  }

  tell_matrix(&s);
  result_note(r, "A passed cell stands for the tests listed here and for these builds, named by their digests, and for nothing else.");
}

/* The line of the model against a line between programs */

typedef struct {
  const char *name;
  const char *with;
  uint32_t size;
} calibration;

static const calibration CALIBRATIONS[] = {
  { "narrow line", "{\"bandwidth\":1000000,\"latencyMs\":2}", 3000000u },
  { "distant line", "{\"bandwidth\":4000000,\"latencyMs\":60}", 6000000u },
  { "lossy line", "{\"bandwidth\":2000000,\"latencyMs\":20,\"loss\":0.01}", 4000000u }
};

static double duration_of(const calibration *c, const char *implementation, uint64_t seed, const run_options *options, check_status *verdict) {
  int model = strcmp(implementation, MODEL) == 0;
  char why[256] = "";
  double value = 0.0;
  lab_text text = { NULL, 0u, 0u };
  run_outcome out;

  lab_printf(&text,
             "{\"schema\":1,\"id\":\"calibration\",\"title\":\"%s\",\"category\":\"network\",\"mode\":\"%s\",\"seed\":%llu,\"timeoutMs\":60000,"
             "\"object\":{\"size\":%u,\"blockSize\":65536},\"participants\":[{\"group\":\"a\",\"implementation\":\"%s\",\"roles\":[\"producer\"]},"
             "{\"group\":\"b\",\"implementation\":\"%s\",\"roles\":[\"consumer\"]}],\"links\":[{\"with\":%s}]}",
             c->name, model ? "logical" : "process", (unsigned long long)seed, c->size, implementation, implementation, c->with);

  json *document = json_read(text.data, text.len, why);

  lab_text_free(&text);

  if (document == NULL) {
    *verdict = CHECK_ENVIRONMENT;

    return 0.0;
  }

  experiment_run(document, c->name, options, &out);
  *verdict = out.verdict;

  const json *metrics = json_get(out.report, "metrics");

  for (const json *m = metrics != NULL ? metrics->first : NULL; m != NULL; m = m->next) {
    if (strcmp(json_str(m, "name", ""), "sim_transfer_duration") == 0) {
      value = json_num(m, "value", 0.0);
    }
  }

  json_free(out.report);

  return value;
}

void calibrate_run(const char *implementation, const run_options *options, lab_result *r) {
  static const char *const COLUMNS[] = { "line", "model, ms", "programs, ms", "ratio", NULL };
  json *table = result_table(r, "The same transfer in the model and between programs", COLUMNS);

  result_set(r, "environment", environment_json(options));

  for (uint32_t i = 0u; i < LAB_COUNT(CALIBRATIONS) && !platform_cancelled(); ++i) {
    check_status first = CHECK_PASSED;
    check_status second = CHECK_PASSED;
    double model = duration_of(&CALIBRATIONS[i], MODEL, 1u, options, &first);
    double real = duration_of(&CALIBRATIONS[i], implementation, 1u, options, &second);
    double ratio = model > 0.0 ? real / model : 0.0;
    json *row = table_row(table);
    char cell[32];

    json_add(row, json_text(CALIBRATIONS[i].name));
    (void)lab_format(cell, sizeof(cell), "%.0f", model);
    json_add(row, json_text(cell));
    (void)lab_format(cell, sizeof(cell), "%.0f", real);
    json_add(row, json_text(cell));
    (void)lab_format(cell, sizeof(cell), "%.2f", ratio);
    json_add(row, json_text(cell));

    if (first != CHECK_PASSED || second != CHECK_PASSED) {
      result_check(r, CALIBRATIONS[i].name, first != CHECK_PASSED ? first : second, HOW, "one of the two transfers did not pass");
    } else {
      /* The model leaves out starting programs and their own waiting, so only the order of size has to fit */
      result_check(r, CALIBRATIONS[i].name, ratio > 0.5 && ratio < 2.0 ? CHECK_PASSED : CHECK_FAILED, HOW, "%.0f ms in the model, %.0f ms between programs", model, real);
    }
  }

  result_note(r, "Both use lines of the laboratory on one computer. This says that they agree with each other, not with any real network.");
}
