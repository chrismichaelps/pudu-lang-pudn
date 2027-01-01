/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What must hold whatever happens, and the run of one simulated experiment.
 */
#include <math.h>
#include <string.h>

#include "world.h"

#define FOUND(out, ok, ...) do { (out)->status = (ok) ? CHECK_PASSED : CHECK_FAILED; (void)lab_format((out)->detail, sizeof((out)->detail), __VA_ARGS__); } while (0)

static unsigned long long num(uint64_t v) { return (unsigned long long)v; }

static void verified_only(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.forged_accepted == 0u, "%llu forged blocks were refused and %llu were kept", num(w->counts.forged_refused), num(w->counts.forged_accepted));
}

/* A finished object is the object, byte for byte */
static void identity(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.false_completions == 0u, "%llu copies were declared finished and %llu of them differed from the object", num(w->counts.completions),
        num(w->counts.false_completions));
  out->status = w->counts.completions == 0u ? CHECK_INCONCLUSIVE : out->status;
}

static void authorized(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.foreign_served == 0u, "%llu attempts without a right were refused and %llu succeeded",
        num(w->counts.authentication_failures + w->counts.foreign_refused), num(w->counts.foreign_served));
}

static void recovers(const world *w, int ending, finding *out) {
  FOUND(out, w->waiting == 0u, "%u participants were still without the object at the end", w->waiting);

  if (out->status == CHECK_FAILED && (ending == 2 || ending == 4)) {
    out->status = CHECK_INCONCLUSIVE; /* It was the laboratory that gave up */
  }
}

static void honest_restart(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.wrong_trusted == 0u, "%llu restarts, %llu damaged blocks found again and %llu trusted unseen", num(w->counts.restarts), num(w->counts.torn),
        num(w->counts.wrong_trusted));
}

static void within_limits(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.limit_violations == 0u, "at most %llu callers at once of %u allowed, %llu limits exceeded", num(w->counts.inbound_most),
        w->scenario->limits.inbound, num(w->counts.limit_violations));
}

static void transitions(const world *w, int ending, finding *out) {
  (void)ending;
  FOUND(out, w->counts.invalid_transitions == 0u, "%llu repeated updates had no effect and %llu had one", num(w->counts.repeats_ignored), num(w->counts.repeats_applied));
}

static void converges(const world *w, int ending, finding *out) {
  (void)ending;

  if (w->scenario->updates == 0u) {
    out->status = CHECK_NOT_EXECUTED;
    (void)lab_format(out->detail, sizeof(out->detail), "the scenario has no updates to agree on");

    return;
  }

  FOUND(out, world_converged(w), "%u updates were made and the participants %s", w->updates_told, world_converged(w) ? "agree on them" : "do not agree");
}

/* Every participant that was not stopped on purpose is still there: trivial for a model */
static void alive(const world *w, int ending, finding *out) {
  (void)w;
  (void)ending;
  out->status = CHECK_NOT_EXECUTED;
  (void)lab_format(out->detail, sizeof(out->detail), "a simulated participant cannot crash by itself; run the process mode");
}

static void clean(const world *w, int ending, finding *out) {
  uint32_t *kept = (uint32_t *)lab_alloc((size_t)w->node_count * 3u, sizeof(uint32_t));
  uint32_t open = 0u;
  uint32_t wrong = 0u;

  (void)ending;

  /* Compares the counts of each participant with those taken from the connections */
  for (uint32_t i = 0u; i < w->connection_count; ++i) {
    const connection *c = &w->connections[i];

    if (c->state != LINE_FREE) {
      ++open;
      kept[3u * c->a]++;
      kept[3u * c->b + 1u] += c->counted;
      wrong += w->nodes[c->a].state != NODE_LIVE;

      if (c->relay != NOBODY) {
        kept[3u * c->relay + 2u] += c->admitted;
      }
    }
  }

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    const sim_node *n = &w->nodes[i];

    wrong += n->outgoing != kept[3u * i] || n->inbound != kept[3u * i + 1u] || n->sessions != kept[3u * i + 2u];
  }

  lab_free(kept);
  FOUND(out, wrong == 0u && open == w->connection_count - w->free_count, "%u connections open at the end, and %u participants or lines that count them otherwise", open, wrong);
}

static void revocation(const world *w, int ending, finding *out) {
  (void)w;
  (void)ending;
  out->status = CHECK_UNSUPPORTED;
  (void)lab_format(out->detail, sizeof(out->detail), "whoever has the link of an object keeps the access it gives; a channel can take back, and pssl security tries that");
}

static const invariant_check CHECKS[INVARIANT_COUNT] = {
  [INVARIANT_VERIFIED_ONLY] = verified_only, [INVARIANT_IDENTITY] = identity, [INVARIANT_AUTHORIZED] = authorized, [INVARIANT_RECOVERS] = recovers,
  [INVARIANT_HONEST_RESTART] = honest_restart, [INVARIANT_LIMITS] = within_limits, [INVARIANT_TRANSITIONS] = transitions, [INVARIANT_CONVERGES] = converges,
  [INVARIANT_ALIVE] = alive, [INVARIANT_CLEAN] = clean, [INVARIANT_REVOCATION] = revocation
};

invariant_check invariant_make(invariant_kind kind) { return CHECKS[kind]; }

static void measure(const world *w, lab_result *r, uint64_t took) {
  const evidence_kind how = EVIDENCE_SIMULATED;
  const sim_counts *c = &w->counts;
  const line_counts *l = &w->line_counts;
  double *times = (double *)lab_alloc(w->node_count, sizeof(double));
  double *firsts = (double *)lab_alloc(w->node_count, sizeof(double));
  uint32_t done = 0u;
  uint32_t wanted = 0u;
  uint64_t stored = 0u;
  uint64_t recovery = 0u;

  for (uint32_t i = 0u; i < w->node_count; ++i) {
    const sim_node *n = &w->nodes[i];

    wanted += n->wants;
    stored += (uint64_t)n->have_count * w->scenario->block_bytes;

    if (n->wants && n->done_at != 0u) {
      times[done] = (double)(n->done_at - n->started_at) / 1e3;
      firsts[done++] = (double)(n->first_at > n->started_at ? n->first_at - n->started_at : 0u) / 1e3;

      if (n->done_at > w->last_fault_at && w->last_fault_at > 0u && n->done_at - w->last_fault_at > recovery) {
        recovery = n->done_at - w->last_fault_at;
      }
    }
  }

  lab_summary duration = summary_of(times, done);
  lab_summary first = summary_of(firsts, done);
  const struct { const char *name; double value; const char *unit; } METRICS[] = {
    { "sim_network_bytes_sent", (double)l->bytes_sent, "bytes" },
    { "sim_network_bytes_received", (double)l->bytes_received, "bytes" },
    { "sim_network_packets_dropped", (double)l->packets_dropped, "packets" },
    { "sim_network_packets_reordered", (double)l->messages_reordered, "messages" },
    { "sim_network_latency", l->arrived > 0u ? (double)l->delay_total / (double)l->arrived / 1e3 : 0.0, "ms" },
    { "sim_network_bandwidth", w->now > 0u ? (double)l->bytes_received * 1e6 / (double)w->now : 0.0, "bytes/s" },
    { "sim_peer_count", w->node_count, "participants" },
    { "sim_peer_connections", (double)c->connects, "connections" },
    { "sim_peer_disconnects", (double)c->disconnects, "connections" },
    { "sim_peer_failures", (double)c->failures, "participants" },
    { "sim_peer_restarts", (double)c->restarts, "participants" },
    { "sim_transfer_completed", done, "participants" },
    { "sim_transfer_completed_share", wanted > 0u ? (double)done / wanted : 0.0, "share" },
    { "sim_transfer_failed_total", wanted - done, "participants" },
    { "sim_transfer_duration", duration.median, "ms" },
    { "sim_transfer_duration_p95", duration.p95, "ms" },
    { "sim_transfer_duration_most", duration.most, "ms" },
    { "sim_transfer_first_verified_byte", first.median, "ms" },
    { "sim_transfer_recovery_duration", (double)recovery / 1e3, "ms" },
    { "sim_transfer_verified_bytes", (double)c->verified * (double)w->scenario->block_bytes, "bytes" },
    { "sim_origin_copies", (double)c->origin_bytes / ((double)w->blocks * (double)w->scenario->block_bytes), "copies" },
    { "sim_relay_active_sessions", (double)c->relay_most_sessions, "sessions" },
    { "sim_relay_bandwidth", w->now > 0u ? (double)c->relay_bytes * 1e6 / (double)w->now : 0.0, "bytes/s" },
    { "sim_relay_dropped_connections", (double)c->relay_refused, "connections" },
    { "sim_relay_queue_depth", (double)c->relay_most_queue, "bytes" },
    { "sim_storage_usage", (double)stored, "bytes" },
    { "sim_storage_failures", (double)(c->write_failures + c->read_failures), "operations" },
    { "sim_storage_evicted", (double)c->evicted, "blocks" },
    { "sim_storage_repaired", (double)c->torn, "blocks" },
    { "sim_invalid_messages_total", (double)c->invalid_messages, "messages" },
    { "sim_integrity_failures_total", (double)c->forged_refused, "blocks" },
    { "sim_integrity_violations_total", (double)c->forged_accepted, "blocks" },
    { "sim_authentication_failures_total", (double)c->authentication_failures, "attempts" },
    { "sim_unauthorized_operations_total", (double)c->foreign_served, "operations" },
    { "sim_resource_limit_violations", (double)c->limit_violations, "violations" },
    { "sim_directory_records_refused", (double)c->records_refused, "records" },
    { "sim_timeouts_total", (double)c->timeouts, "timeouts" },
    { "sim_time", (double)w->now / 1e3, "ms" },
    { "sim_events_total", (double)c->processed, "events" }
  };

  for (uint32_t i = 0u; i < LAB_COUNT(METRICS); ++i) {
    result_metric(r, METRICS[i].name, METRICS[i].value, METRICS[i].unit, how);
  }

  /* About the laboratory rather than the experiment, and different every time */
  json *cost = json_new(JSON_OBJECT);

  json_set(cost, "wallMs", json_number((double)took / 1e3));
  json_set(cost, "eventsPerSecond", json_number(took > 0u ? floor((double)c->processed * 1e6 / (double)took) : 0.0));
  json_set(cost, "memoryBytes", json_number((double)lab_memory_used()));
  result_set(r, "cost", cost);
  lab_free(times);
  lab_free(firsts);
}

void logical_run(const lab_scenario *s, const char *folder, uint64_t trace_lines, lab_result *r) {
  static const char *const ENDINGS[] = { "nothing was left to do", "the simulated time ran out", "it needed more events than allowed", "somebody stopped it", "more events waited at once than this laboratory keeps" };
  char path[LAB_PATH_BYTES];
  char digest[65];

  if (folder != NULL) {
    lab_join(path, folder, "events.csv");
  }

  for (uint32_t g = 0u; g < s->group_count; ++g) {
    if (strcmp(s->groups[g].implementation, "model") != 0) {
      result_check(r, "prepared", CHECK_UNSUPPORTED, EVIDENCE_SIMULATED, "%s runs a real program, which needs the process or mixed mode", s->groups[g].name);

      return;
    }
  }

  if (s->topology.kind == TOPOLOGY_CIRCLE) {
    circle_run(s, r);

    return;
  }

  uint64_t begun = lab_now_us();
  lab_trace *trace = trace_new(folder != NULL ? path : NULL, trace_lines, s->id);
  world *w = world_new(s, trace);
  int ending = world_run(w);
  uint64_t took = lab_now_us() - begun;

  world_note(w, "end", TRACE_NOBODY, TRACE_NOBODY, w->counts.processed, 0u);
  trace_end(trace, digest);
  result_set(r, "trace", json_text(digest));
  result_set(r, "ending", json_text(ENDINGS[ending]));

  if (ending == 2 || ending == 4) {
    result_check(r, "finished", CHECK_INCONCLUSIVE, EVIDENCE_SIMULATED, "%s", ENDINGS[ending]);
  }

  if (ending == 3) {
    result_check(r, "finished", CHECK_NOT_EXECUTED, EVIDENCE_SIMULATED, "%s", ENDINGS[ending]);
    world_free(w);

    return;
  }

  for (uint32_t i = 0u; i < INVARIANT_COUNT; ++i) {
    if ((s->invariants >> i & 1u) != 0u) {
      finding found = { CHECK_INCONCLUSIVE, "" };

      invariant_make((invariant_kind)i)(w, ending, &found);
      result_check(r, INVARIANT_NAMES[i], found.status, EVIDENCE_SIMULATED, "%s", found.detail);
    }
  }

  measure(w, r, took);
  result_expect(r, s, EVIDENCE_SIMULATED);

  if (w->waiting > 0u && (s->invariants >> INVARIANT_RECOVERS & 1u) == 0u) {
    result_note(r, "%u participants did not finish, and this scenario does not demand it. The check called recovers would.", w->waiting);
  }

  result_note(r, "This is a model of the protocol. No socket was opened and no PUDN program ran, so it says nothing about their code.");
  world_free(w);
}
