/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What an experiment with real programs has shown.
 */
#include <string.h>

#include "digest.h"
#include "experiment.h"

#define HOW EVIDENCE_PROCESS

static unsigned long long num(uint64_t v) { return (unsigned long long)v; }

/* Asks a sharing program for things it must not give. Counts attempts and successes. */
static void probe(const experiment *x, const part *p, uint32_t *tried, uint32_t *given, uint32_t *silent) {
  static const wire_spoil WRONG = { NULL, 1, 0 };
  char other[65];
  wire_session s;
  lab_text body = { NULL, 0u, 0u };
  uint64_t deadline = lab_now_us() + 5u * LAB_SECOND;
  int fd = net_connect(part_listen(p), deadline);

  if (fd < 0) {
    ++*silent;

    return;
  }

  ++*tried;
  *given += session_call(&s, fd, x->object.root, CAPS_PLAIN, &WRONG, deadline) == 0;
  net_close(fd);
  sha256_hex("another object", 14u, other);
  fd = net_connect(part_listen(p), deadline);

  if (fd >= 0 && session_call(&s, fd, x->object.root, CAPS_PLAIN, NULL, deadline) == 0) {
    static const frame_kind ASKED[] = { KIND_GETB, KIND_DESC, KIND_MAP };

    for (uint32_t i = 0u; i < LAB_COUNT(ASKED); ++i) {
      ++*tried;

      if (session_send(&s, ASKED[i], other, 64u, deadline) != 0 || session_receive(&s, &body, deadline) < 0) {
        break;
      }

      *given += body.len > 0u;
    }
  } else {
    ++*silent;
  }

  net_close(fd);
  lab_text_free(&body);
}

static void judge_access(experiment *x) {
  uint32_t tried = 0u;
  uint32_t given = 0u;
  uint32_t silent = 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    const part *p = &x->parts[i];
    int hostile = p->is_model && behaviour_make(x->scenario->groups[p->group].behaviour)->hostile;

    if (p->serves && !hostile && p->state == PART_WORKING) {
      probe(x, p, &tried, &given, &silent);
    }
  }

  given += (uint32_t)x->callers.foreign_served;
  tried += (uint32_t)(x->callers.refused + x->callers.foreign + x->callers.foreign_served);
  result_metric(x->result, "sim_unauthorized_operations_total", given, "operations", HOW);
  result_metric(x->result, "sim_authentication_failures_total", (double)(x->peers.refused + x->callers.refused), "attempts", HOW);

  if ((x->scenario->invariants >> INVARIANT_AUTHORIZED & 1u) != 0u) {
    result_check(x->result, INVARIANT_NAMES[INVARIANT_AUTHORIZED], given > 0u ? CHECK_FAILED : tried == 0u || silent > 0u ? CHECK_INCONCLUSIVE : CHECK_PASSED, HOW,
                 "%u requests without a right, %u of them served, %u programs did not answer", tried, given, silent);
  }
}

static const char *instrument_report(const char *text) {
  static const char *const SIGNS[] = { "ERROR: AddressSanitizer", "WARNING: ThreadSanitizer", "runtime error:", "ERROR: LeakSanitizer", "WARNING: MemorySanitizer" };

  for (uint32_t i = 0u; i < LAB_COUNT(SIGNS); ++i) {
    if (strstr(text, SIGNS[i]) != NULL) {
      return SIGNS[i];
    }
  }

  return NULL;
}

static void put_metrics(experiment *x) {
  lab_result *r = x->result;
  double *times = (double *)lab_alloc(x->count, sizeof(double));
  uint32_t done = 0u;
  uint32_t wanted = 0u;
  uint32_t restarts = 0u;
  uint32_t failures = 0u;
  uint32_t programs = 0u;
  double processor = 0.0;
  uint64_t memory = 0u;
  uint32_t files = 0u;
  uint64_t recovery = 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    const part *p = &x->parts[i];

    wanted += (uint32_t)p->fetches;
    restarts += p->restarts;
    failures += p->crashes;
    programs += !p->is_model;
    processor += p->processor;
    memory = p->most_memory > memory ? p->most_memory : memory;
    files = p->most_files > files ? p->most_files : files;

    if (p->fetches && p->done_at != 0u) {
      times[done++] = (double)(p->done_at - p->started_at) / 1e3;

      if (x->last_fault_at > 0u && p->done_at > x->last_fault_at && p->done_at - x->last_fault_at > recovery) {
        recovery = p->done_at - x->last_fault_at;
      }
    }
  }

  lab_summary time = summary_of(times, done);

  lab_free(times);
  result_metric(r, "sim_peer_count", x->count, "participants", HOW);
  result_metric(r, "sim_process_count", programs, "programs", HOW);
  result_metric(r, "sim_peer_restarts", restarts, "participants", HOW);
  result_metric(r, "sim_peer_failures", failures, "participants", HOW);
  result_metric(r, "sim_transfer_completed", done, "participants", HOW);
  result_metric(r, "sim_transfer_completed_share", wanted > 0u ? (double)done / wanted : 0.0, "share", HOW);
  result_metric(r, "sim_transfer_failed_total", wanted - done, "participants", HOW);
  result_metric(r, "sim_transfer_verified_bytes", (double)done * (double)x->object.size, "bytes", HOW);
  result_metric(r, "sim_transfer_duration", time.median, "ms", HOW);
  result_metric(r, "sim_transfer_duration_p95", time.p95, "ms", HOW);
  result_metric(r, "sim_transfer_recovery_duration", (double)recovery / 1e3, "ms", HOW);
  result_metric(r, "sim_process_cpu_usage", processor, "seconds", HOW);
  result_metric(r, "sim_process_memory_usage", (double)memory, "bytes", HOW);
  result_metric(r, "sim_process_file_descriptors", files, "files", HOW);
  result_metric(r, "sim_integrity_failures_total", (double)x->callers.wrong_blocks, "blocks", HOW);
  result_metric(r, "sim_spoiled_answers_total", (double)x->peers.spoiled, "answers", HOW);
  result_metric(r, "sim_hostile_requests_total", (double)x->callers.requests, "requests", HOW);

  if (x->meetings.joins > 0u) {
    result_metric(r, "sim_relay_active_sessions", (double)x->meetings.sessions_most, "sessions", HOW);
    result_metric(r, "sim_relay_bytes", (double)x->meetings.bytes, "bytes", HOW);
    result_metric(r, "sim_relay_dropped_connections", (double)x->meetings.refused, "connections", HOW);
    result_metric(r, "sim_directory_records", (double)x->meetings.records, "records", HOW);
  }

  if (x->lines.messages > 0u) {
    result_metric(r, "sim_network_bytes_sent", (double)x->lines.bytes_sent, "bytes", HOW);
    result_metric(r, "sim_network_bytes_received", (double)x->lines.bytes_received, "bytes", HOW);
    result_metric(r, "sim_network_packets_dropped", (double)x->lines.packets_dropped, "packets", HOW);
    result_metric(r, "sim_network_latency", x->lines.measured_arrived > 0u ? (double)x->lines.measured_delay_total / (double)x->lines.measured_arrived / 1e3 : 0.0, "ms", HOW);
  }
}

static uint32_t ports_open(const experiment *x) {
  uint32_t open = 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    int fd = net_connect(x->parts[i].port, lab_now_us() + LAB_SECOND);

    open += fd >= 0;
    net_close(fd);
  }

  return open;
}

void experiment_judge(experiment *x, int cancelled) {
  lab_result *r = x->result;
  uint32_t wanted = 0u;
  uint32_t done = 0u;
  uint32_t wrong = 0u;
  uint32_t crashes = 0u;
  uint32_t over = 0u;
  uint32_t restarts = 0u;
  uint32_t again = 0u;
  const char *sign = NULL;
  const char *said = "";

#define WANTED(invariant) ((x->scenario->invariants >> (invariant) & 1u) != 0u)
  /* Callers end before the probes */
  for (uint32_t i = 0u; i < x->count; ++i) {
    if (x->parts[i].caller != NULL) {
      part_stop(x, i, 0);
    }
  }

  judge_access(x);

  uint32_t refused = 0u;
  uint32_t translated = 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    const part *p = &x->parts[i];

    if (p->gate != NULL) {
      int outside = net_connect(p->port, lab_now_us() + LAB_SECOND);
      int inside = net_connect(p->inside, lab_now_us() + LAB_SECOND);
      char byte = 0;
      long heard = outside >= 0 ? net_read_some(outside, &byte, 1u, lab_now_us() + LAB_SECOND) : -1;

      translated++;
      refused += heard == 0 && inside >= 0;
      net_close(outside);
      net_close(inside);
    }
  }

  for (uint32_t i = 0u; i < x->count; ++i) {
    const part *p = &x->parts[i];

    part_look(x, i);
    wanted += (uint32_t)p->fetches;
    done += p->fetches && p->done_at != 0u;
    again += p->fetches && p->done_at != 0u && p->restarts > 0u;
    wrong += (uint32_t)(p->wrong != 0);
    crashes += p->crashes;
    over += p->over_limit;
    restarts += p->restarts;
    said = p->said[0] != '\0' && (p->crashes > 0u || p->over_limit > 0u || (p->fetches && p->done_at == 0u)) ? p->said : said;
    part_stop(x, i, 0);

    char *text = NULL;
    size_t len = 0u;

    if (!p->is_model && lab_read_file(p->log, 64u << 20, &text, &len) == 0) {
      sign = sign == NULL ? instrument_report(text) : sign;
      lab_free(text);
    }
  }

  for (uint32_t i = 0u; i < x->scenario->group_count * x->count; ++i) {
    if (x->proxies[i] != NULL) {
      proxy_counts(x->proxies[i], &x->lines);
    }
  }

  uint32_t running = process_running_count();
  uint32_t escaped = process_escaped_count() - x->escaped;
  uint32_t open = ports_open(x);

  put_metrics(x);

  if (translated > 0u) {
    result_metric(r, "sim_translation_refused", refused, "ports", HOW);
    result_check(r, "translated", refused == translated ? CHECK_PASSED : CHECK_FAILED, HOW, "%u of %u outside ports closed without an answer while the inside port answered", refused,
                 translated);
  }

  result_metric(r, "sim_integrity_violations_total", wrong, "copies", HOW);
  result_metric(r, "sim_resource_limit_violations", over, "programs", HOW);
  result_expect(r, x->scenario, HOW);

  if (cancelled) {
    result_check(r, "finished", CHECK_NOT_EXECUTED, HOW, "it was cancelled before its end");
  }

  if (WANTED(INVARIANT_VERIFIED_ONLY)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_VERIFIED_ONLY], wrong > 0u ? CHECK_FAILED : done == 0u && wanted > 0u ? CHECK_INCONCLUSIVE : CHECK_PASSED, HOW,
                 "%llu spoiled answers were sent and %u finished copies hold one", num(x->peers.spoiled), wrong);
  }

  if (WANTED(INVARIANT_IDENTITY)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_IDENTITY], wrong > 0u ? CHECK_FAILED : done == 0u ? CHECK_INCONCLUSIVE : CHECK_PASSED, HOW,
                 "%u copies were compared byte for byte and %u differ", done, wrong);
  }

  if (WANTED(INVARIANT_RECOVERS)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_RECOVERS], cancelled ? CHECK_NOT_EXECUTED : done == wanted ? CHECK_PASSED : CHECK_FAILED, HOW,
                 "%u of %u participants have the object%s%s", done, wanted, done < wanted && said[0] != '\0' ? "; one said: " : "", done < wanted ? said : "");
  }

  if (WANTED(INVARIANT_HONEST_RESTART)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_HONEST_RESTART], wrong > 0u ? CHECK_FAILED : again == 0u ? CHECK_INCONCLUSIVE : CHECK_PASSED, HOW,
                 "%u restarts, after which %u participants finished", restarts, again);
  }

  if (WANTED(INVARIANT_LIMITS)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_LIMITS], over > 0u ? CHECK_FAILED : CHECK_PASSED, HOW, "%u programs were ended for using more than allowed", over);
  }

  if (WANTED(INVARIANT_ALIVE)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_ALIVE], crashes > 0u || sign != NULL ? CHECK_FAILED : CHECK_PASSED, HOW, "%u programs crashed%s%s", crashes,
                 sign != NULL ? "; an instrument reported " : "", sign != NULL ? sign : "");
  }

  if (WANTED(INVARIANT_CLEAN)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_CLEAN], running > 0u || open > 0u || escaped > 0u ? CHECK_FAILED : CHECK_PASSED, HOW,
                 "%u programs still ran after the end, %u ports still answered and %u programs had left their group", running, open, escaped);
  }

  if (WANTED(INVARIANT_CONVERGES) || WANTED(INVARIANT_TRANSITIONS)) {
    result_check(r, "shared state", CHECK_NOT_EXECUTED, HOW, "the protocol keeps no shared state between programs; the logical mode has a model of it");
  }

  if (WANTED(INVARIANT_REVOCATION)) {
    result_check(r, INVARIANT_NAMES[INVARIANT_REVOCATION], CHECK_UNSUPPORTED, HOW, "whoever has the link of an object keeps the access it gives; a channel can take back, and pssl security tries that");
  }

  if (done < wanted && !WANTED(INVARIANT_RECOVERS)) {
    result_note(r, "%u participants did not finish, and this scenario does not demand it. The check called recovers would.", wanted - done);
  }

  if (x->scenario->mode == MODE_NETWORK) {
    result_note(r, "It ran from one place at one time. Other networks may behave otherwise.");
  } else {
    result_note(r, "All programs ran on one computer. Lines between them were imitated by the laboratory, so this is no measurement of a physical network.");
  }

  result_note(r, "Programs depend on how the system schedules them, so another run gives other times and another trace.");

  if (x->lines.messages > 0u && !x->kept_to_ports) {
    result_note(r, "Peers that learn of each other from a third one connect directly, past the imitated lines.");
  } else if (x->lines.messages > 0u) {
    result_note(r, "Programs could connect only to the ports they were given, so a peer learned from a third one still met the imitated line.");
  }

  for (uint32_t i = 0u; i < x->count; ++i) {
    if (x->parts[i].volume) {
      result_note(r, "A participant wrote on a volume of its own, smaller than the disk of this computer.");
      break;
    }
  }
}
