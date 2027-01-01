/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The laboratory is not trusted either. Its pieces are held against results
 * that are known beforehand, and its checks against participants that are
 * wrong on purpose: a check that never fails shows nothing.
 *
 * Started with --child, this program is the misbehaving program of its own tests.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "digest.h"
#include "run.h"

static uint32_t g_checks = 0u;
static uint32_t g_failed = 0u;
static char g_self[LAB_PATH_BYTES];
static char g_folder[LAB_PATH_BYTES];
static const char *g_adapters = NULL;

#define EXPECT(condition) expect((condition) != 0, #condition, __LINE__)

static void expect(int ok, const char *what, int line) {
  ++g_checks;

  if (!ok) {
    ++g_failed;
    fprintf(stderr, "  line %d: %s\n", line, what);
  }
}

/* Time and order */

static void test_schedule(void) {
  event_queue queue = { NULL, 0u, 0u, 0u };
  lab_random random = lab_random_from(1u, "schedule");
  sim_event e;
  uint64_t last = 0u;
  uint64_t last_order = 0u;
  uint32_t count = 0u;

  for (uint32_t i = 0u; i < 20000u; ++i) {
    sim_event one = { .at = lab_random_below(&random, 500u), .a = i };

    queue_push(&queue, one);
  }

  while (queue_pop(&queue, &e)) {
    int in_order = e.at > last || (e.at == last && (count == 0u || e.order > last_order));

    if (!in_order) {
      EXPECT(in_order);
      break;
    }

    last = e.at;
    last_order = e.order;
    ++count;
  }

  EXPECT(count == 20000u);
  EXPECT(!queue_pop(&queue, &e));
  lab_free(queue.events);
}

/* The same numbers for the same seed, with the first ones known */
static void test_random(void) {
  lab_random one = lab_random_from(7u, "lines");
  lab_random two = lab_random_from(7u, "lines");
  lab_random other = lab_random_from(7u, "faults");
  uint32_t same = 0u;
  uint32_t hits = 0u;
  uint32_t buckets[10] = { 0u };

  for (uint32_t i = 0u; i < 1000u; ++i) {
    uint64_t value = lab_random_next(&one);

    EXPECT(value == lab_random_next(&two));
    same += value == lab_random_next(&other);
  }

  EXPECT(same == 0u);

  for (uint32_t i = 0u; i < 100000u; ++i) {
    hits += (uint32_t)lab_random_chance(&one, 0.3);
    buckets[lab_random_below(&one, 10u)]++;
  }

  EXPECT(hits > 29000u && hits < 31000u);

  for (uint32_t i = 0u; i < 10u; ++i) {
    EXPECT(buckets[i] > 9500u && buckets[i] < 10500u);
  }

  EXPECT(lab_random_below(&one, 1u) == 0u);
  EXPECT(!lab_random_chance(&one, 0.0) && lab_random_chance(&one, 1.0));
}

/* Lines, against what arithmetic says */

typedef struct {
  uint32_t lost, twice, late, damaged, out_of_order;
  uint64_t last;
  double delay;
  line_counts counts;
} line_result;

static line_result send_many(const lab_link *link, uint32_t messages, uint64_t bytes, uint64_t gap, int reliable) {
  line_state state = { 0u, 0u, 0u, 0u, 0u };
  lab_random random = lab_random_from(3u, "test");
  line_result r;
  uint64_t before = 0u;
  uint64_t sender_free = 0u;

  memset(&r, 0, sizeof(r));

  for (uint32_t i = 0u; i < messages; ++i) {
    uint64_t now = i * gap;
    transit t = line_send(link, &state, now, bytes, &sender_free, 0u, reliable, &random, &r.counts);

    r.lost += t.lost;
    r.twice += t.twice;
    r.late += t.late;
    r.damaged += t.damaged;

    if (!t.lost) {
      r.out_of_order += t.arrives < before && !t.late;
      before = t.late ? before : t.arrives;
      r.last = t.arrives > r.last ? t.arrives : r.last;
      r.delay += (double)(t.arrives - now) / messages;
    }
  }

  return r;
}

static void test_lines(void) {
  /* 100 messages of 10,000 bytes at 1,000,000 bytes per second take one second, and the last needs 50 ms more to arrive */
  lab_link narrow = { .bandwidth = 1000000u, .latency = 50u * LAB_MS, .mtu = 1500u };
  line_result r = send_many(&narrow, 100u, 10000u, 0u, 1);

  EXPECT(r.last > 1040u * LAB_MS && r.last < 1110u * LAB_MS);
  EXPECT(r.counts.bytes_sent >= 1000000u && r.counts.bytes_sent < 1060000u);
  EXPECT(r.lost == 0u && r.twice == 0u && r.late == 0u && r.damaged == 0u && r.out_of_order == 0u);

  lab_link distant = { .latency = 80u * LAB_MS, .mtu = 1500u };

  r = send_many(&distant, 100u, 100u, 10u * LAB_MS, 1);
  EXPECT(fabs(r.delay - 80.0 * LAB_MS) < 1.0 * LAB_MS);

  /* A datagram that is lost stays lost; a reliable line sends it again, later */
  lab_link lossy = { .latency = 10u * LAB_MS, .loss = 0.1, .mtu = 1500u };

  r = send_many(&lossy, 20000u, 500u, LAB_MS, 0);
  EXPECT(r.lost > 1800u && r.lost < 2200u);
  r = send_many(&lossy, 20000u, 500u, LAB_MS, 1);
  EXPECT(r.lost == 0u && r.counts.packets_dropped > 1800u && r.counts.packets_resent == r.counts.packets_dropped);
  EXPECT(r.delay > 11.0 * LAB_MS);

  lab_link every = { .drop_every = 10u, .mtu = 1500u };

  r = send_many(&every, 1000u, 500u, LAB_MS, 0);
  EXPECT(r.lost == 100u);

  lab_link odd = { .latency = 20u * LAB_MS, .duplicate = 0.2, .reorder = 0.1, .corrupt = 0.05, .message_loss = 0.02, .mtu = 1500u };

  r = send_many(&odd, 20000u, 500u, LAB_MS, 1);
  EXPECT(r.twice > 3600u && r.twice < 4400u);
  EXPECT(r.late > 1700u && r.late < 2300u);
  EXPECT(r.damaged > 850u && r.damaged < 1150u);
  EXPECT(r.lost > 300u && r.lost < 500u);
  EXPECT(r.out_of_order == 0u);

  lab_link shaken = { .latency = 20u * LAB_MS, .jitter = 15u * LAB_MS, .mtu = 1500u };

  r = send_many(&shaken, 5000u, 500u, LAB_MS, 1);
  EXPECT(r.out_of_order == 0u);
}

/* Documents */

static lab_scenario *read_scenario(const char *text, char why[256]) {
  char reason[160] = "";
  json *document = json_read(text, strlen(text), reason);

  (void)lab_format(why, 256u, "%s", reason);

  return document != NULL ? scenario_from(document, why) : NULL;
}

#define SCENARIO(more) \
  "{\"schema\":1,\"id\":\"t\",\"title\":\"t\",\"category\":\"functional\",\"mode\":\"logical\",\"object\":{\"size\":1000000,\"blockSize\":10000}," \
  "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"peer\"],\"count\":5}]" more "}"

static void test_documents(void) {
  static const char *const WRONG[] = {
    "", "[]", "{", "{\"schema\":2}", "{\"schema\":1,\"id\":\"A\"}", SCENARIO(",\"nobody\":1"), SCENARIO(",\"seed\":-1"), SCENARIO(",\"seed\":1.5"), SCENARIO(",\"timeoutMs\":0"),
    SCENARIO(",\"links\":[{\"with\":{\"loss\":2}}]"), SCENARIO(",\"links\":[{\"profile\":\"moon\"}]"), SCENARIO(",\"links\":[{\"from\":\"x\"}]"),
    SCENARIO(",\"faults\":[{\"action\":\"explode\",\"group\":\"b\"}]"), SCENARIO(",\"faults\":[{\"action\":\"stop\"}]"), SCENARIO(",\"invariants\":[\"converges\"]"),
    SCENARIO(",\"invariants\":[\"luck\"]"), SCENARIO(",\"seed\":1,\"seed\":2"), SCENARIO(",\"limits\":{\"connections\":1000}"), SCENARIO(",\"expect\":[{\"min\":1}]"),
    SCENARIO(",\"links\":[{\"with\":{\"burstLoss\":0.9,\"burstLength\":4}}]"),
    SCENARIO(",\"faults\":[{\"action\":\"link\",\"atMs\":1,\"line\":{\"with\":{\"burstLoss\":0.6,\"burstLength\":1}}}]")
  };
  char why[256] = "";
  lab_scenario *s = read_scenario(SCENARIO(""), why);

  EXPECT(s != NULL && s->node_count == 6u && s->groups[1].first == 1u);
  scenario_free(s);

  for (uint32_t i = 0u; i < LAB_COUNT(WRONG); ++i) {
    why[0] = '\0';
    s = read_scenario(WRONG[i], why);

    if (s != NULL || why[0] == '\0') {
      fprintf(stderr, "  accepted or refused without a reason: %s\n", WRONG[i]);
    }

    EXPECT(s == NULL && why[0] != '\0');
    scenario_free(s);
  }

  /* Written twice it stays the same, whatever the spacing was */
  char reason[160];
  static const char LOOSE[] = "{ \"b\" : [1, 2.50 ,-3e2,true,null], \"a\":{\"x\":\"\\u00e9\\n\"}}";
  json *one = json_read(LOOSE, sizeof(LOOSE) - 1u, reason);
  lab_text first = { NULL, 0u, 0u };
  lab_text second = { NULL, 0u, 0u };

  EXPECT(one != NULL);
  json_write(&first, one, 1);

  json *two = json_read(first.data, first.len, reason);

  EXPECT(two != NULL);
  json_write(&second, two, 1);
  EXPECT(first.len == second.len && memcmp(first.data, second.data, first.len) == 0);
  json_free(one);
  json_free(two);
  lab_text_free(&first);
  lab_text_free(&second);

  /* Changes by place */
  json *document = json_read(SCENARIO(""), sizeof(SCENARIO("")) - 1u, reason);

  EXPECT(scenario_change(document, "participants.1.count", "9", why) == 0);
  EXPECT(scenario_change(document, "participants.*.region", "2", why) == 0);
  EXPECT(scenario_change(document, "participants.7.count", "9", why) != 0);
  EXPECT(scenario_change(document, "limits.window", "4", why) == 0);
  s = scenario_from(document, why);
  EXPECT(s != NULL && s->groups[1].count == 9u && s->groups[0].region == 2u && s->limits.window == 4u);
  scenario_free(s);
}

/* Settings without effect in a mode are listed */
static void test_unused(void) {
  char why[256] = "";
  lab_text unused = { NULL, 0u, 0u };
  lab_scenario *s = read_scenario(SCENARIO(",\"limits\":{\"window\":4,\"openFiles\":64}"), why);

  EXPECT(s != NULL);
  scenario_unused(s, &unused);
  EXPECT(unused.len > 0u && strcmp(unused.data, "limits.openFiles") == 0);
  lab_text_free(&unused);

  s->mode = MODE_PROCESS;
  scenario_unused(s, &unused);
  EXPECT(unused.len > 0u && strstr(unused.data, "limits.window") != NULL && strstr(unused.data, "openFiles") == NULL);
  lab_text_free(&unused);
  scenario_free(s);
}

static void test_joining(void) {
  static const char BASE[] = SCENARIO(",\"seed\":5");
  static const char CHILD[] = "{\"extends\":\"base.json\",\"id\":\"child\",\"object\":{\"size\":5}}";
  static const char LOOP[] = "{\"extends\":\"loop.json\"}";
  static const char AWAY[] = "{\"extends\":\"../../etc/hosts\"}";
  char path[LAB_PATH_BYTES];
  char why[256] = "";

  lab_join(path, g_folder, "base.json");
  EXPECT(lab_write_file(path, BASE, sizeof(BASE) - 1u, 0600u) == 0);
  lab_join(path, g_folder, "loop.json");
  EXPECT(lab_write_file(path, LOOP, sizeof(LOOP) - 1u, 0600u) == 0);
  EXPECT(scenario_load(path, why) == NULL);
  lab_join(path, g_folder, "away.json");
  EXPECT(lab_write_file(path, AWAY, sizeof(AWAY) - 1u, 0600u) == 0);
  EXPECT(scenario_load(path, why) == NULL && strstr(why, "outside") != NULL);
  lab_join(path, g_folder, "child.json");
  EXPECT(lab_write_file(path, CHILD, sizeof(CHILD) - 1u, 0600u) == 0);

  lab_scenario *s = scenario_load(path, why);

  EXPECT(s != NULL && strcmp(s->id, "child") == 0 && s->seed == 5u && s->object_bytes == 5u && s->block_bytes == 10000u);
  scenario_free(s);
}

/* Simulations, and participants that are wrong on purpose */

static check_status simulate(const char *text, const char *check, char trace[65], lab_result **keep) {
  char why[256] = "";
  lab_scenario *s = read_scenario(text, why);
  check_status found = CHECK_NOT_EXECUTED;

  if (s == NULL) {
    fprintf(stderr, "  %s\n", why);

    return CHECK_ENVIRONMENT;
  }

  lab_result *r = result_new(s, "experiment");

  logical_run(s, NULL, 0u, r);

  const json *report = result_json(r);
  const json *checks = json_get(report, "checks");

  for (const json *c = checks->first; c != NULL; c = c->next) {
    for (uint32_t i = 0u; check != NULL && strcmp(json_str(c, "name", ""), check) == 0 && i < CHECK_COUNT; ++i) {
      found = strcmp(json_str(c, "status", ""), STATUS_NAMES[i]) == 0 ? (check_status)i : found;
    }
  }

  if (trace != NULL) {
    (void)lab_format(trace, 65u, "%s", json_str(report, "trace", ""));
  }

  if (check == NULL) {
    found = result_verdict(r);
  }

  if (keep != NULL) {
    *keep = r;
  } else {
    result_free(r);
  }

  scenario_free(s);

  return found;
}

static void test_repeatable(void) {
  static const char TEXT[] = SCENARIO(",\"topology\":{\"kind\":\"mesh\"},\"links\":[{\"profile\":\"unstable\"}],\"seed\":11,"
                                      "\"faults\":[{\"action\":\"crash\",\"group\":\"b\",\"count\":2,\"atMs\":900,\"forMs\":500}]");
  static const char OTHER[] = SCENARIO(",\"topology\":{\"kind\":\"mesh\"},\"links\":[{\"profile\":\"unstable\"}],\"seed\":12,"
                                       "\"faults\":[{\"action\":\"crash\",\"group\":\"b\",\"count\":2,\"atMs\":900,\"forMs\":500}]");
  char one[65] = "1";
  char two[65] = "2";
  char three[65] = "3";

  EXPECT(simulate(TEXT, NULL, one, NULL) == CHECK_PASSED);
  EXPECT(simulate(TEXT, NULL, two, NULL) == CHECK_PASSED);
  EXPECT(simulate(OTHER, NULL, three, NULL) == CHECK_PASSED);
  EXPECT(strlen(one) == 64u && strcmp(one, two) == 0 && strcmp(one, three) != 0);
}

/* Each check has to notice the participant that breaks its rule, and only then may it be believed when it passes */
static void test_checks_notice(void) {
  static const char HEAD[] = "{\"schema\":1,\"id\":\"t\",\"title\":\"t\",\"category\":\"security\",\"mode\":\"logical\",\"timeoutMs\":600000,"
                             "\"object\":{\"size\":2000000,\"blockSize\":20000},\"topology\":{\"kind\":\"mesh\"},\"links\":[{\"profile\":\"lan\"}],";
  static const struct { const char *check; const char *right; const char *wrong; } CASES[] = {
    { "verified-only",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"x\",\"roles\":[\"producer\"],\"behaviour\":\"corrupt\"},{\"group\":\"b\",\"roles\":[\"peer\"],\"count\":4}]}",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"x\",\"roles\":[\"producer\"],\"behaviour\":\"corrupt\"},"
      "{\"group\":\"b\",\"roles\":[\"peer\"],\"count\":4,\"defects\":[\"no-verify\"]}]}" },
    { "identity",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"x\",\"roles\":[\"producer\"],\"behaviour\":\"substitute\"},{\"group\":\"b\",\"roles\":[\"peer\"],\"count\":4}]}",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"x\",\"roles\":[\"producer\"],\"behaviour\":\"substitute\"},"
      "{\"group\":\"b\",\"roles\":[\"peer\"],\"count\":4,\"defects\":[\"no-verify\"]}]}" },
    { "authorized",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"x\",\"roles\":[\"consumer\"],\"behaviour\":\"intruder\",\"withoutLink\":true},{\"group\":\"b\",\"roles\":[\"peer\"]}]}",
      "\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"],\"defects\":[\"no-auth\"]},{\"group\":\"x\",\"roles\":[\"consumer\"],\"behaviour\":\"intruder\",\"withoutLink\":true},"
      "{\"group\":\"b\",\"roles\":[\"peer\"]}]}" }
  };

  for (uint32_t i = 0u; i < LAB_COUNT(CASES); ++i) {
    lab_text right = { NULL, 0u, 0u };
    lab_text wrong = { NULL, 0u, 0u };

    lab_printf(&right, "%s%s", HEAD, CASES[i].right);
    lab_printf(&wrong, "%s%s", HEAD, CASES[i].wrong);

    check_status first = simulate(right.data, CASES[i].check, NULL, NULL);
    check_status second = simulate(wrong.data, CASES[i].check, NULL, NULL);

    if (first != CHECK_PASSED || second != CHECK_FAILED) {
      fprintf(stderr, "  %s: %s for the right one, %s for the wrong one\n", CASES[i].check, STATUS_NAMES[first], STATUS_NAMES[second]);
    }

    EXPECT(first == CHECK_PASSED);
    EXPECT(second == CHECK_FAILED);
    lab_text_free(&right);
    lab_text_free(&wrong);
  }
}

/* What the numbers of a transfer have to be: 1,000,000 bytes to five, and never less than that on the lines */
static void test_accounting(void) {
  static const char TEXT[] = SCENARIO(",\"topology\":{\"kind\":\"star\"},\"links\":[{\"with\":{\"bandwidth\":10000000,\"latencyMs\":10}}]");
  lab_result *r = NULL;
  double value = 0.0;

  EXPECT(simulate(TEXT, NULL, NULL, &r) == CHECK_PASSED);
  EXPECT(result_metric_get(r, "sim_transfer_verified_bytes", &value) && value == 5000000.0);
  EXPECT(result_metric_get(r, "sim_network_bytes_sent", &value) && value > 5000000.0 && value < 6000000.0);
  EXPECT(result_metric_get(r, "sim_transfer_completed", &value) && value == 5.0);
  EXPECT(result_metric_get(r, "sim_transfer_duration", &value) && value > 100.0);
  EXPECT(result_metric_get(r, "sim_network_bytes_received", &value) && value >= 5000000.0);
  result_free(r);

  /* Bytes that a partition stops are not counted as received, and the report says who did not finish */
  static const char CUT[] = SCENARIO(",\"timeoutMs\":2000,\"faults\":[{\"action\":\"partition\",\"sides\":[[\"a\"],[\"b\"]],\"atMs\":0}]");
  const json *limits;
  int noted = 0;

  (void)simulate(CUT, NULL, NULL, &r);
  EXPECT(r != NULL && result_metric_get(r, "sim_network_bytes_received", &value) && value == 0.0);
  limits = json_get(result_json(r), "limits");

  for (const json *n = limits != NULL ? limits->first : NULL; n != NULL; n = n->next) {
    noted |= strstr(n->text != NULL ? n->text : "", "did not finish") != NULL;
  }

  EXPECT(noted);
  result_free(r);
}

/* The commit is found in a packed list of branches, and from a checkout that keeps its git folder elsewhere */
static void test_revision(void) {
  static const char HASH[] = "0123456789abcdef0123456789abcdef01234567";
  char repo[LAB_PATH_BYTES];
  char git[LAB_PATH_BYTES];
  char refs[LAB_PATH_BYTES];
  char inside[LAB_PATH_BYTES];
  char work[LAB_PATH_BYTES];
  char tree[LAB_PATH_BYTES];
  char path[LAB_PATH_BYTES];
  char text[160];
  run_options options;
  json *environment;

  memset(&options, 0, sizeof(options));
  lab_join(repo, g_folder, "repo");
  lab_join(git, repo, ".git");
  lab_join(refs, git, "refs");
  lab_join(inside, repo, "inside");
  EXPECT(lab_make_folder(refs) == 0 && lab_make_folder(inside) == 0);
  lab_join(path, git, "HEAD");
  EXPECT(lab_write_file(path, "ref: refs/heads/dev\n", strlen("ref: refs/heads/dev\n"), 0600u) == 0);
  (void)lab_format(text, sizeof(text), "%s refs/heads/dev\n", HASH);
  lab_join(path, git, "packed-refs");
  EXPECT(lab_write_file(path, text, strlen(text), 0600u) == 0);
  options.real.adapters = inside;
  environment = environment_json(&options);
  EXPECT(strcmp(json_str(environment, "revision", ""), HASH) == 0);
  EXPECT(strcmp(json_str(environment, "tree", ""), "unknown") == 0);
  json_free(environment);

  lab_join(work, g_folder, "checkout");
  lab_join(tree, git, "worktrees");
  lab_join(tree, tree, "one");
  EXPECT(lab_make_folder(work) == 0 && lab_make_folder(tree) == 0);
  lab_join(path, work, ".git");
  EXPECT(lab_write_file(path, "gitdir: ../repo/.git/worktrees/one\n", strlen("gitdir: ../repo/.git/worktrees/one\n"), 0600u) == 0);
  lab_join(path, tree, "HEAD");
  EXPECT(lab_write_file(path, "ref: refs/heads/dev\n", strlen("ref: refs/heads/dev\n"), 0600u) == 0);
  lab_join(path, tree, "commondir");
  EXPECT(lab_write_file(path, "../..\n", strlen("../..\n"), 0600u) == 0);
  options.real.adapters = work;
  environment = environment_json(&options);
  EXPECT(strcmp(json_str(environment, "revision", ""), HASH) == 0);
  EXPECT(strcmp(json_str(environment, "tree", ""), "unknown") == 0);
  json_free(environment);

  real_options real;
  lab_adapter *peer;
  lab_adapter *engine;
  char why[256] = "";
  char script[65];
  char digest[65];
  char path_script[LAB_PATH_BYTES];

  memset(&real, 0, sizeof(real));
  real.adapters = g_adapters;
  peer = adapter_load(&real, "reference-peer", why);
  engine = adapter_load(&real, "pudn", why);
  EXPECT(peer != NULL && engine != NULL);

  if (peer != NULL && engine != NULL) {
    adapter_script(peer, script);
    adapter_script(engine, digest);
    lab_join(path_script, g_adapters, "../../conformance/peer.py");
    EXPECT(strlen(script) == 64u && sha256_file(path_script, digest) == 0 && strcmp(script, digest) == 0);
    adapter_script(engine, script);
    EXPECT(strcmp(script, "none") == 0);
  }

  adapter_free(peer);
  adapter_free(engine);
  options.real.adapters = g_adapters;
  environment = environment_json(&options);
  EXPECT(strcmp(json_str(environment, "tree", ""), "unknown") != 0);
  json_free(environment);
}

/* Reports */

static void test_reports(void) {
  lab_result *r = result_new(NULL, "test");
  static const char *const COLUMNS[] = { "one", "two", NULL };
  double value = 0.0;

  EXPECT(result_verdict(r) == CHECK_NOT_EXECUTED);
  result_check(r, "a", CHECK_UNSUPPORTED, EVIDENCE_SIMULATED, "x");
  EXPECT(result_verdict(r) == CHECK_UNSUPPORTED);
  result_check(r, "b", CHECK_PASSED, EVIDENCE_SIMULATED, "=1+1,\"quoted\" | cell \x1b[31m");
  EXPECT(result_verdict(r) == CHECK_PASSED);
  result_check(r, "c", CHECK_NOT_EXECUTED, EVIDENCE_SIMULATED, "x");
  EXPECT(result_verdict(r) == CHECK_NOT_EXECUTED);
  result_check(r, "d", CHECK_INCONCLUSIVE, EVIDENCE_SIMULATED, "x");
  EXPECT(result_verdict(r) == CHECK_INCONCLUSIVE);
  result_check(r, "e", CHECK_ENVIRONMENT, EVIDENCE_SIMULATED, "x");
  EXPECT(result_verdict(r) == CHECK_ENVIRONMENT);
  result_check(r, "f", CHECK_FAILED, EVIDENCE_SIMULATED, "x");
  EXPECT(result_verdict(r) == CHECK_FAILED && result_exit(CHECK_FAILED) == 1 && result_exit(CHECK_PASSED) == 0);
  result_metric(r, "m", 1.25, "s", EVIDENCE_SIMULATED);
  EXPECT(result_metric_get(r, "m", &value) && value == 1.25);

  json *row = table_row(result_table(r, "Table", COLUMNS));

  json_add(row, json_text("first"));
  json_add(row, json_whole(77u));

  /* Every format tells the same, and none lets through what a terminal would obey */
  for (uint32_t i = 0u; REPORT_FORMATS[i] != NULL; ++i) {
    lab_text out = { NULL, 0u, 0u };

    report_make(REPORT_FORMATS[i])(&out, result_json(r));
    lab_put(&out, "", 1u);
    EXPECT(strstr(out.data, "failed") != NULL && strstr(out.data, "1.25") != NULL && strstr(out.data, "77") != NULL);
    EXPECT(strchr(out.data, 0x1b) == NULL);
    lab_text_free(&out);
  }

  EXPECT(report_make("pdf") == NULL);
  result_free(r);

  double values[] = { 4.0, 1.0, 3.0, 2.0 };
  lab_summary s = summary_of(values, 4u);

  EXPECT(s.mean == 2.5 && s.median == 2.5 && s.least == 1.0 && s.most == 4.0 && fabs(s.deviation - 1.2909944) < 1e-6);
}

/* Examples whose results are published */
static void test_digests(void) {
  char hex[65];
  char many[65];
  sha256 s;
  uint8_t digest[32];

  sha256_hex("abc", 3u, hex);
  EXPECT(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
  sha256_begin(&s);

  for (uint32_t i = 0u; i < 1000u; ++i) {
    sha256_add(&s, "abcdefg", 7u);
  }

  sha256_end(&s, digest);
  lab_hex(digest, sizeof(digest), hex);

  lab_text text = { NULL, 0u, 0u };

  for (uint32_t i = 0u; i < 1000u; ++i) {
    lab_puts(&text, "abcdefg");
  }

  sha256_hex(text.data, text.len, many);
  EXPECT(strcmp(hex, many) == 0);
  lab_text_free(&text);

  uint8_t wide[64];
  char long_hex[129];
  uint8_t key[32];
  uint8_t signature[64];
  uint8_t changed[64];

  sha512_of("abc", 3u, wide);
  lab_hex(wide, sizeof(wide), long_hex);
  EXPECT(strcmp(long_hex, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f") == 0);
  EXPECT(lab_unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", 32u, key) == 0);
  EXPECT(lab_unhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", 64u, signature) == 0);
  EXPECT(ed25519_verify(signature, "", 0u, key) == 0);
  memcpy(changed, signature, sizeof(changed));
  changed[0] ^= 1u;
  EXPECT(ed25519_verify(changed, "", 0u, key) != 0);
}

/* Programs */

/* Whether a file could be marked as one that never changes, which no rule about writing covers */
static int attributes_open(void) {
#ifdef __linux__
  long flags = 0x40;
  int fd = open("/etc/hostname", O_RDONLY | O_CLOEXEC);

  errno = 0;

  int open_to_us = ioctl(fd, 0x40086602ul, &flags) == 0 || (errno != EPERM && errno != EACCES);

  if (fd >= 0) {
    close(fd);
  }

  return open_to_us;
#else
  return 0;
#endif
}

static int child(const char *what) {
  if (strcmp(what, "say") == 0) {
    puts("ready");

    return getenv("HOME") == NULL ? 7 : 8;
  }

  if (strcmp(what, "flood") == 0) {
    for (uint32_t i = 0u; i < 200000u; ++i) {
      puts("more and more and more");
    }

    return 0;
  }

  if (strcmp(what, "crash") == 0) {
    /* The system ends the program, also when an instrument handles this signal */
    (void)signal(SIGSEGV, SIG_DFL);
    (void)raise(SIGSEGV);
  }

  if (strcmp(what, "stubborn") == 0) {
    (void)signal(SIGTERM, SIG_IGN);
    puts("ready");
    fflush(stdout);
  }

  if (strcmp(what, "spin") == 0) {
    for (volatile uint64_t i = 0u;; i = i + 1u) {
    }
  }

  /* The child takes the memory while the parent waits */
  if (strcmp(what, "family") == 0) {
    pid_t pid = fork();

    if (pid == 0) {
      what = "hungry";
    } else {
      (void)waitpid(pid, NULL, 0);

      return 0;
    }
  }

  /* Four children, each below the limit */
  if (strcmp(what, "crew") == 0) {
    for (uint32_t i = 0u; i < 4u; ++i) {
      if (fork() == 0) {
        clock_t begun = clock();

        while ((double)(clock() - begun) / CLOCKS_PER_SEC < 0.7) {
        }

        return 0;
      }
    }

    while (wait(NULL) > 0) {
    }

    lab_sleep_us(LAB_SECOND);

    return 0;
  }

  /* More children than are kept count of */
  if (strcmp(what, "horde") == 0) {
    for (uint32_t i = 0u; i < 140u; ++i) {
      if (fork() == 0) {
        lab_sleep_us(20u * LAB_SECOND);

        return 0;
      }
    }

    lab_sleep_us(20u * LAB_SECOND);

    return 0;
  }

  /* A child outside the group, and a parent that ends first */
  if (strcmp(what, "deserter") == 0 || strcmp(what, "quick deserter") == 0) {
    pid_t pid = fork();

    if (pid == 0) {
      int fd;

      (void)setsid();
      fd = open(what[0] == 'q' ? "left-quick" : "left-slow", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

      if (fd >= 0) {
        (void)close(fd);
      }
    } else {
      printf("left %ld\n", (long)pid);
      fflush(stdout);
      lab_sleep_us(what[0] == 'q' ? 0u : 500u * LAB_MS);

      return 0;
    }
  }

  if (strcmp(what, "files") == 0) {
    uint32_t open_now = 0u;

    for (int fd = 3; fd < 256; ++fd) {
      open_now += fcntl(fd, F_GETFD) >= 0;
    }

    printf("open %u\n", open_now);

    return 0;
  }

  if (strcmp(what, "hungry") == 0) {
    for (uint32_t i = 0u; i < 4000u; ++i) {
      volatile char *more = (volatile char *)malloc(1u << 20);

      if (more == NULL) {
        return 9;
      }

      for (uint32_t at = 0u; at < 1u << 20; at += 512u) {
        more[at] = (char)(at / 512u + i);
      }

      lab_sleep_us(2u * LAB_MS);
    }
  }

  if (strcmp(what, "ports") == 0) {
    const char *allowed = getenv("ALLOWED");
    const char *other = getenv("OTHER");
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    int first = socket(AF_INET, SOCK_STREAM, 0);
    int second = socket(AF_INET, SOCK_STREAM, 0);

    to.sin_port = htons((uint16_t)strtoul(allowed != NULL ? allowed : "0", NULL, 10));

    int reached = first >= 0 && connect(first, (struct sockaddr *)&to, sizeof(to)) == 0;

    to.sin_port = htons((uint16_t)strtoul(other != NULL ? other : "0", NULL, 10));

    int missed = second >= 0 && connect(second, (struct sockaddr *)&to, sizeof(to)) == 0;

    printf("allowed %s, other %s\n", reached ? "reached" : "refused", missed ? "reached" : "refused");
    close(first);
    close(second);

    return 0;
  }

  if (strcmp(what, "outside") == 0) {
    const char *path = getenv("OUTSIDE");
    FILE *fp = fopen(path != NULL ? path : "/nowhere", "w");
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(9u) };
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    /* An address kept for documents, which leads nowhere */
    to.sin_addr.s_addr = htonl(0xc0000201u);

    int sent = fd >= 0 && sendto(fd, "x", 1u, 0, (struct sockaddr *)&to, sizeof(to)) == 1;

    printf("file %s, network %s, attributes %s\n", fp != NULL ? "written" : "refused", sent ? "reached" : "refused", attributes_open() ? "open" : "refused");

    if (fp != NULL) {
      fclose(fp);
    }

    return 0;
  }

  for (;;) {
    lab_sleep_us(100u * LAB_MS);
  }
}

static process_limits usual_limits(void) { return (process_limits){ .memory = 1u << 30, .processor = 20u, .open_files = 64u, .file_bytes = 0u, .output = 4096u }; }

static lab_process *start_child_ports(const char *what, process_limits limits, int isolated, const char *const *env, const uint16_t *ports, uint32_t port_count) {
  static const char *const NOTHING[] = { "PATH=/usr/bin:/bin", NULL };
  const char *argv[] = { g_self, "--child", what, NULL };
  process_plan plan = { what, argv, env != NULL ? env : NOTHING, g_folder, NULL, limits, isolated, ports, port_count };
  char why[256] = "";
  lab_process *p = process_start(&plan, why);

  if (p == NULL) {
    fprintf(stderr, "  %s\n", why);
  }

  return p;
}

static lab_process *start_child(const char *what, process_limits limits, int isolated, const char *const *env) {
  return start_child_ports(what, limits, isolated, env, NULL, 0u);
}

static void test_programs(void) {
  size_t len = 0u;
  lab_process *p = start_child("say", usual_limits(), 0, NULL);

  EXPECT(p != NULL && process_wait(p, 10u * LAB_SECOND) == PROCESS_EXITED && process_status(p) == 7);

  char *said = process_output(p, &len);

  EXPECT(strcmp(said, "ready\n") == 0);
  lab_free(said);
  process_free(p);

  p = start_child("flood", usual_limits(), 0, NULL);
  EXPECT(process_wait(p, 20u * LAB_SECOND) == PROCESS_EXITED);
  said = process_output(p, &len);
  EXPECT(len <= 8192u);
  lab_free(said);
  process_free(p);

  p = start_child("crash", usual_limits(), 0, NULL);
  EXPECT(process_wait(p, 20u * LAB_SECOND) == PROCESS_CRASHED);
  process_free(p);

  p = start_child("stubborn", usual_limits(), 0, NULL);
  said = process_wait_line(p, "ready", 10u * LAB_SECOND);
  EXPECT(said != NULL);
  lab_free(said);
  EXPECT(process_wait(p, 100u * LAB_MS) == PROCESS_RUNNING);
  EXPECT(process_stop(p, 300u * LAB_MS) == PROCESS_KILLED);
  process_free(p);

  process_limits small = usual_limits();

  small.processor = 1u;
  p = start_child("spin", small, 0, NULL);

  process_state state = process_wait(p, 20u * LAB_SECOND);

  EXPECT(state == PROCESS_OVER_LIMIT);
  process_free(p);

  small = usual_limits();
  small.memory = 200u << 20;
  p = start_child("hungry", small, 0, NULL);
  state = process_wait(p, 60u * LAB_SECOND);
  EXPECT(state == PROCESS_OVER_LIMIT);
  EXPECT(process_measure(p).most_memory < 600u << 20);
  process_free(p);
  EXPECT(process_running_count() == 0u);
}

/* Use, limits and end of a program together with all it started */
static void test_families(void) {
  size_t len = 0u;
  process_limits small = usual_limits();

  small.memory = 200u << 20;

  lab_process *p = start_child("family", small, 0, NULL);

  EXPECT(process_wait(p, 60u * LAB_SECOND) == PROCESS_OVER_LIMIT);
  EXPECT(process_measure(p).most_memory > 200u << 20 && process_measure(p).most_memory < 600u << 20);
  process_free(p);

  small = usual_limits();
  small.processor = 2u;
  p = start_child("crew", small, 0, NULL);
  EXPECT(process_wait(p, 60u * LAB_SECOND) == PROCESS_OVER_LIMIT);
  process_free(p);

  p = start_child("horde", usual_limits(), 0, NULL);
  EXPECT(process_wait(p, 60u * LAB_SECOND) == PROCESS_OVER_LIMIT);
  process_free(p);

  /* Descriptors of the laboratory are not open in the program */
  int mine = dup(1);

  p = start_child("files", usual_limits(), 0, NULL);
  (void)process_wait(p, 10u * LAB_SECOND);

  char *said = process_output(p, &len);

  EXPECT(strcmp(said, "open 0\n") == 0);
  lab_free(said);
  process_free(p);
  (void)close(mine);

  uint32_t before = process_escaped_count();
  char mark[LAB_PATH_BYTES];

  lab_join(mark, g_folder, "left-slow");
  (void)unlink(mark);
  p = start_child("deserter", usual_limits(), 0, NULL);
  (void)process_wait(p, 10u * LAB_SECOND);
  said = process_output(p, &len);

  long left = strncmp(said, "left ", 5u) == 0 ? strtol(said + 5, NULL, 10) : 0;

  lab_free(said);
  process_free(p);
  lab_sleep_us(50u * LAB_MS);
  EXPECT(left > 1 && kill((pid_t)left, 0) != 0);
  EXPECT(process_escaped_count() == before + 1u || (access(mark, F_OK) != 0 && process_escaped_count() == before));

  if (left > 1) {
    (void)kill((pid_t)left, SIGKILL);
  }

  /* A child that leaves the group at once is ended, and reported if it left */
  before = process_escaped_count();
  lab_join(mark, g_folder, "left-quick");
  (void)unlink(mark);
  p = start_child("quick deserter", usual_limits(), 0, NULL);
  (void)process_wait(p, 10u * LAB_SECOND);
  said = process_output(p, &len);
  left = strncmp(said, "left ", 5u) == 0 ? strtol(said + 5, NULL, 10) : 0;
  lab_free(said);
  process_free(p);
  lab_sleep_us(50u * LAB_MS);
  EXPECT(left > 1 && kill((pid_t)left, 0) != 0);
  EXPECT(process_escaped_count() == before + 1u || (access(mark, F_OK) != 0 && process_escaped_count() == before));

  if (left > 1) {
    (void)kill((pid_t)left, SIGKILL);
  }
}

/* A program cannot put a link where its folder was, and so choose what the next one may write */
static void test_folder_stays(void) {
  char folder[LAB_PATH_BYTES];
  char why[256] = "";
  size_t len = 0u;

  lab_join(folder, g_folder, "swapped");
  EXPECT(lab_make_folder(folder) == 0);

  const char *argv[] = { "/bin/sh", "-c", "here=$PWD; rmdir \"$here\" && ln -s /private/tmp \"$here\"; echo tried", NULL };
  const char *env[] = { "PATH=/usr/bin:/bin", NULL };
  process_plan plan = { "swapper", argv, env, folder, NULL, usual_limits(), 1, NULL, 0u };
  lab_process *p = process_start(&plan, why);

  EXPECT(p != NULL);

  if (p == NULL) {
    return;
  }

  (void)process_wait(p, 10u * LAB_SECOND);

  char *said = process_output(p, &len);
  struct stat st;

  EXPECT(strstr(said, "tried") != NULL && lstat(folder, &st) == 0 && S_ISDIR(st.st_mode));
  lab_free(said);
  process_free(p);
}

/* What the walls promise on this system is what they do */
static void test_ports(void) {
  uint16_t allowed = 0u;
  uint16_t other = 0u;
  int first = net_listen(0u, &allowed);
  int second = net_listen(0u, &other);
  char allowed_text[16];
  char other_text[16];

  EXPECT(first >= 0 && second >= 0);
  (void)lab_format(allowed_text, sizeof(allowed_text), "ALLOWED=%u", (unsigned)allowed);
  (void)lab_format(other_text, sizeof(other_text), "OTHER=%u", (unsigned)other);

  const char *env[] = { "PATH=/usr/bin:/bin", allowed_text, other_text, NULL };
  uint16_t ports[] = { allowed };
  lab_process *p = start_child_ports("ports", usual_limits(), 0, env, ports, 1u);

  if (p == NULL) {
    fprintf(stderr, "  ports: not kept here, so not tested\n");
    net_close(first);
    net_close(second);

    return;
  }

  (void)process_wait(p, 10u * LAB_SECOND);

  size_t len = 0u;
  char *said = process_output(p, &len);

  EXPECT(strstr(said, "allowed reached") != NULL);
  EXPECT(strstr(said, "other refused") != NULL);
  lab_free(said);
  process_free(p);
  net_close(first);
  net_close(second);
}

static void test_volume(void) {
  char folder[LAB_PATH_BYTES];
  char mount[LAB_PATH_BYTES];
  char first[LAB_PATH_BYTES];
  char second[LAB_PATH_BYTES];
  char why[256] = "";
  char bytes[16] = "0123456789abcde";

  lab_join(folder, g_folder, "volume");
  EXPECT(lab_make_folder(folder) == 0);

  if (volume_open(folder, 8u * 1024u * 1024u, why) != 0) {
    fprintf(stderr, "  volume: not made here, so not tested\n");

    return;
  }

  lab_join(mount, folder, "out");
  lab_join(first, mount, "small");
  lab_join(second, mount, "later");

  int fd = open(first, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

  EXPECT(fd >= 0 && write(fd, bytes, sizeof(bytes)) == (ssize_t)sizeof(bytes));
  net_close(fd);
  EXPECT(volume_fill(mount) == 0);

  fd = open(second, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  EXPECT(fd < 0 || write(fd, bytes, sizeof(bytes)) < 0);

  if (fd >= 0) {
    net_close(fd);
  }

  volume_empty(mount);
  fd = open(second, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  EXPECT(fd >= 0 && write(fd, bytes, sizeof(bytes)) == (ssize_t)sizeof(bytes));
  net_close(fd);
  volume_close(folder);
  EXPECT(lab_remove_tree(folder) == 0);
}

static void test_walls(void) {
  uint32_t count = 0u;
  const wall *walls = isolation_walls(&count);
  char outside[LAB_PATH_BYTES + 16u];
  size_t len = 0u;
  int network = 0;
  int files = 0;

  for (uint32_t i = 0u; i < count; ++i) {
    network |= strstr(walls[i].what, "network limited to this computer") != NULL && walls[i].state == WALL_YES;
    files |= strstr(walls[i].what, "files written in the folder") != NULL && walls[i].state == WALL_YES;
  }

  (void)lab_format(outside, sizeof(outside), "OUTSIDE=%s-outside", g_folder);

  /* The search for leaks at the end of a program examines the process by a call that the walls refuse */
  const char *env[] = { "PATH=/usr/bin:/bin", outside, "ASAN_OPTIONS=detect_leaks=0", NULL };
  lab_process *p = start_child("outside", usual_limits(), 1, env);

  if (p == NULL) {
    fprintf(stderr, "  isolation: not available here, so not tested\n");

    return;
  }

  (void)process_wait(p, 10u * LAB_SECOND);

  char *said = process_output(p, &len);

  if (strstr(said, "file ") == NULL) {
    fprintf(stderr, "  behind the walls: %s\n", said);
  }

  EXPECT(!files || strstr(said, "file refused") != NULL);
  EXPECT(!files || strstr(said, "attributes refused") != NULL);
  EXPECT(!network || strstr(said, "network refused") != NULL);
  (void)unlink(outside + 8);
  lab_free(said);
  process_free(p);
  test_folder_stays();
}

/* A laboratory that was killed leaves a list, and the next one ends what is on it */
/* Which instruments a computer has is its own matter, but what is said about them has to be right */
static void test_instruments(void) {
  instrument found[INSTRUMENTS_MOST];
  char folder[LAB_PATH_BYTES];

  lab_join(folder, g_folder, "instruments");
  EXPECT(lab_make_folder(folder) == 0);

  uint32_t count = instruments_look(folder, found, INSTRUMENTS_MOST);

  EXPECT(count > 0u && count < INSTRUMENTS_MOST);

  for (uint32_t i = 0u; i < count; ++i) {
    EXPECT(found[i].state == WALL_YES ? found[i].how[0] == '/' : found[i].how[0] != '\0');
  }

  EXPECT(instruments_look(folder, found, 1u) == 1u);
}

static void test_leftovers(void) {
  char ledger[LAB_PATH_BYTES];

  lab_join(ledger, g_folder, "ledger");
  process_ledger(ledger);

  lab_process *p = start_child("stubborn", usual_limits(), 0, NULL);
  char *said = process_wait_line(p, "ready", 10u * LAB_SECOND);

  EXPECT(said != NULL && kill((pid_t)process_id(p), 0) == 0);
  lab_free(said);
  EXPECT(process_end_leftovers(ledger) == 1u);
  EXPECT(process_wait(p, 5u * LAB_SECOND) != PROCESS_RUNNING);
  process_free(p);
  EXPECT(process_end_leftovers(ledger) == 0u);
  process_ledger("");
}

/* Workspaces and secrets */

static void test_workspace(void) {
  lab_workspace w;
  char why[256] = "";
  char path[LAB_PATH_BYTES];
  char run[LAB_PATH_BYTES];
  char again[LAB_PATH_BYTES];
  char mine[LAB_PATH_BYTES];

  lab_join(path, g_folder, "full");
  EXPECT(lab_make_folder(path) == 0);
  lab_join(mine, path, "thesis.txt");
  EXPECT(lab_write_file(mine, "mine", 4u, 0600u) == 0);
  EXPECT(workspace_open(&w, path, why) != 0 && lab_exists(mine));
  lab_join(path, g_folder, "ws");
  EXPECT(workspace_open(&w, path, why) == 0 && workspace_open(&w, path, why) == 0);
  EXPECT(workspace_run(&w, "a", run, why) == 0 && workspace_run(&w, "a", again, why) == 0 && strcmp(run, again) != 0);

  clean_counts n = workspace_clean(&w, 1);

  EXPECT(n.runs == 2u && !lab_exists(run));
}

static void test_secrets(void) {
  char text[LAB_PATH_BYTES + 256u];
  lab_text out = { NULL, 0u, 0u };
  const char *home = getenv("HOME");

  (void)lab_format(text, sizeof(text), "{\"link\":\"pudn://v1/abc?meta=1\", \"h\":\"Bearer 1234\"} %s/file token=99 end", home != NULL ? home : "");
  redact(&out, text, strlen(text));
  lab_put(&out, "", 1u);
  EXPECT(strstr(out.data, "abc") == NULL && strstr(out.data, "1234") == NULL && strstr(out.data, "99") == NULL);
  EXPECT(strstr(out.data, "\"h\"") != NULL && strstr(out.data, " end") != NULL);
  EXPECT(home == NULL || strlen(home) < 2u || strstr(out.data, home) == NULL);
  lab_text_free(&out);
}

/* A path is resolved within its room, or not at all */
static void test_paths(void) {
  char out[LAB_PATH_BYTES] = "kept";
  char path[LAB_PATH_BYTES];

  lab_join(path, g_folder, "not there");
  EXPECT(lab_real_path(path, out) != 0 && strcmp(out, "kept") == 0);
  lab_join(path, g_folder, "./.");
  EXPECT(lab_real_path(path, out) == 0 && strcmp(out, g_folder) == 0);
}

/* A bundle that somebody changed is not run */
static void test_bundles(void) {
  lab_workspace w;
  run_options options;
  run_outcome out;
  char why[256] = "";
  char reason[160] = "";
  char path[LAB_PATH_BYTES];
  char bundle[LAB_PATH_BYTES];
  static const char TEXT[] = SCENARIO(",\"links\":[{\"profile\":\"lan\"}]");

  memset(&options, 0, sizeof(options));
  lab_join(path, g_folder, "ws");
  EXPECT(workspace_open(&w, path, why) == 0);
  options.workspace = &w;
  options.real.adapters = g_adapters;
  options.real.trace_lines = 100u;
  options.bundles = 1;
  experiment_run(json_read(TEXT, sizeof(TEXT) - 1u, reason), "test", &options, &out);
  EXPECT(out.verdict == CHECK_PASSED);
  EXPECT(json_get(out.report, "implementations") != NULL);
  EXPECT(strlen(json_str(json_get(out.report, "environment"), "program", "")) == 64u);
  EXPECT(json_get(json_get(out.report, "environment"), "revision") != NULL);
  EXPECT(strcmp(json_str(json_get(out.report, "environment"), "tree", ""), "clean") == 0 ||
         strcmp(json_str(json_get(out.report, "environment"), "tree", ""), "changed") == 0 ||
         strcmp(json_str(json_get(out.report, "environment"), "tree", ""), "unknown") == 0);
  json_free(out.report);
  lab_join(bundle, out.folder, "bundle");

  lab_result *r = result_new(NULL, "replay");

  replay_run(bundle, &options, r);
  EXPECT(result_verdict(r) == CHECK_PASSED);
  result_free(r);
  lab_join(path, bundle, "scenario.json");
  EXPECT(lab_write_file(path, TEXT, sizeof(TEXT) - 1u, 0600u) == 0);
  r = result_new(NULL, "replay");
  replay_run(bundle, &options, r);
  EXPECT(result_verdict(r) == CHECK_ENVIRONMENT);
  result_free(r);
}

/* The network mode asks first */
static void test_permission(void) {
  static const char TEXT[] = "{\"schema\":1,\"id\":\"t\",\"title\":\"t\",\"category\":\"network\",\"mode\":\"network\",\"object\":{\"link\":\"pudn://v1/x\"},"
                             "\"participants\":[{\"group\":\"a\",\"implementation\":\"pudn\",\"roles\":[\"consumer\"]}]}";
  char why[256] = "";
  lab_scenario *s = read_scenario(TEXT, why);

  EXPECT(s != NULL);

  if (s != NULL) {
    lab_result *r = result_new(s, "experiment");
    real_options options = { .adapters = g_adapters, .folder = g_folder };

    real_run(s, &options, r);
    EXPECT(result_verdict(r) == CHECK_NOT_EXECUTED);
    result_free(r);
  }

  scenario_free(s);
}

static const struct { const char *name; void (*run)(void); } TESTS[] = {
  { "events come in the order of their time", test_schedule }, { "equal seeds give equal chance", test_random }, { "lines do what arithmetic says", test_lines },
  { "documents are strict", test_documents }, { "settings without effect are listed", test_unused }, { "documents join", test_joining }, { "a history repeats", test_repeatable }, { "checks notice what is wrong", test_checks_notice },
  { "bytes add up", test_accounting }, { "the commit is found", test_revision }, { "reports agree", test_reports }, { "digests are the published ones", test_digests }, { "programs keep to their limits", test_programs },
  { "what a program starts counts as the program", test_families }, { "a program connects only to the ports it was given", test_ports }, { "a volume of its own fills and empties", test_volume }, { "walls hold", test_walls }, { "instruments are tried", test_instruments }, { "nothing is left behind", test_leftovers }, { "workspaces touch nothing else", test_workspace }, { "secrets stay out", test_secrets }, { "paths fit their room", test_paths },
  { "bundles repeat and cannot be changed", test_bundles }, { "the network asks first", test_permission }
};

int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], "--child") == 0) {
    return child(argv[2]);
  }

  if (argc != 3 || lab_real_path(argv[0], g_self) != 0 || lab_real_path(argv[1], g_folder) != 0) {
    fprintf(stderr, "Usage: %s FOLDER ADAPTERS\n", argv[0]);

    return 2;
  }

  g_adapters = argv[2];

  for (uint32_t i = 0u; i < LAB_COUNT(TESTS); ++i) {
    uint32_t before = g_failed;
    size_t memory = lab_memory_used();

    TESTS[i].run();
    expect(lab_memory_used() <= memory, "memory was given back", __LINE__);
    printf("  [%s] %s\n", g_failed == before ? "OK" : "FAIL", TESTS[i].name);
  }

  printf("%u checks, %u failed\n", g_checks, g_failed);

  return g_failed == 0u ? 0 : 1;
}
