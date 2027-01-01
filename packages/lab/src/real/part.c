/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The life of one participant that is a program or a peer of the laboratory.
 */
#include <stdlib.h>
#include <string.h>

#include "experiment.h"

#define READY_TIME (20u * LAB_SECOND)
#define STOP_TIME (3u * LAB_SECOND)
#define RETRY LAB_SECOND

static const lab_group *group_at(const experiment *x, uint32_t who) { return &x->scenario->groups[x->parts[who].group]; }

void experiment_event(experiment *x, const char *kind, uint32_t who, uint64_t value, uint8_t severity) {
  trace_event(x->trace, lab_now_us() - x->opened, kind, who, TRACE_NOBODY, value, severity);
}

/* The port at which a group reaches a participant: its own, or that of a line in between */
static uint16_t reach(const experiment *x, uint32_t from_group, uint32_t who) {
  const lab_proxy *line = x->proxies[from_group * x->count + who];

  return line != NULL ? proxy_port(line) : x->parts[who].port;
}

static int is_relay(const experiment *x, uint32_t who) { return HAS_ROLE(group_at(x, who)->roles, ROLE_RELAY); }

static int is_directory(const experiment *x, uint32_t who) { return HAS_ROLE(group_at(x, who)->roles, ROLE_DIRECTORY); }

/* Addresses of all relays or all directories; NULL without any */
static char *addresses(const experiment *x, uint32_t group, int (*wanted)(const experiment *, uint32_t)) {
  lab_text out = { NULL, 0u, 0u };

  for (uint32_t i = 0u; i < x->count; ++i) {
    if (wanted(x, i)) {
      lab_printf(&out, "%s127.0.0.1:%u", out.len > 0u ? "," : "", wanted == is_relay ? reach(x, group, i) : x->parts[i].port);
    }
  }

  return out.data;
}

/* Whether any line stands between programs */
static int lines_between(const experiment *x) {
  for (uint32_t i = 0u; i < x->scenario->group_count * x->count; ++i) {
    if (x->proxies[i] != NULL) {
      return 1;
    }
  }

  return 0;
}

/* The gateway port a daemon named, or 0 */
static uint16_t gateway_of(const part *p) {
  size_t len = 0u;
  char *text = p->daemon != NULL ? process_output(p->daemon, &len) : NULL;
  const char *at = text != NULL ? strstr(text, "gateway on http://127.0.0.1:") : NULL;
  uint16_t port = at != NULL ? (uint16_t)strtoul(at + 28, NULL, 10) : 0u;

  lab_free(text);

  return port;
}

static void add_port(uint16_t *ports, uint32_t *count, uint16_t port) {
  for (uint32_t i = 0u; i < *count; ++i) {
    if (ports[i] == port) {
      return;
    }
  }

  if (port != 0u) {
    ports[(*count)++] = port;
  }
}

/* The ports this command may connect to, when lines stand between the programs */
static uint32_t ports_for(experiment *x, uint32_t who, command_kind kind, uint16_t *ports) {
  const part *p = &x->parts[who];
  uint32_t count = 0u;

  if (!lines_between(x)) {
    return 0u;
  }

  if (kind == COMMAND_DAEMON || kind == COMMAND_RELAY || kind == COMMAND_DIRECTORY) {
    for (uint32_t i = 0u; i < x->count; ++i) {
      if (i != who && (x->parts[i].serves || is_relay(x, i) || is_directory(x, i))) {
        add_port(ports, &count, is_directory(x, i) ? x->parts[i].port : reach(x, p->group, i));
      }
    }
  } else {
    add_port(ports, &count, gateway_of(p));
  }

  if (count > 0u) {
    x->kept_to_ports = 1;
  }

  return count;
}

/* The link as this participant gets it: with the ways it has to the others */
static char *link_for(const experiment *x, uint32_t who) {
  topology_kind shape = x->scenario->topology.kind;
  uint32_t group = x->parts[who].group;
  wire_link link = x->link;
  lab_text out = { NULL, 0u, 0u };

  if (x->scenario->external[0] != '\0') {
    return lab_copy(x->scenario->external);
  }

  /* Honest ones and others take turns */
  for (uint32_t pass = 0u; pass < 2u; ++pass) {
    for (uint32_t i = 0u; i < x->count && link.peer_count < (pass == 0u ? 4u : 8u); ++i) {
      uint32_t other = (who + i) % x->count;
      const lab_group *g = group_at(x, other);
      int honest = !behaviour_make(g->behaviour)->hostile;

      if (x->parts[other].serves && !g->hidden && honest == (pass == 0u) && shape != TOPOLOGY_RELAY && shape != TOPOLOGY_MULTI_RELAY && shape != TOPOLOGY_DIRECTORY) {
        (void)lab_format(link.peers[link.peer_count++], WIRE_ENDPOINT, "127.0.0.1:%u", reach(x, group, other));
      }
    }
  }

  for (uint32_t i = 0u; i < x->count && link.relay_count < 4u; ++i) {
    if (is_relay(x, i)) {
      (void)lab_format(link.relays[link.relay_count++], WIRE_ENDPOINT, "127.0.0.1:%u", reach(x, group, i));
    }
  }

  link_write(&out, &link);

  return out.data;
}

static lab_process *run_command(experiment *x, uint32_t who, command_kind kind, const char *link, char why[256]) {
  part *p = &x->parts[who];
  const lab_group *g = group_at(x, who);
  char *relays = is_relay(x, who) ? NULL : addresses(x, p->group, is_relay);
  char *directories = addresses(x, p->group, is_directory);
  uint16_t ports[64];
  adapter_values v = {
    .folder = p->folder, .output = p->output, .input = p->input, .name = x->object.name, .descriptor = x->descriptor, .link = link, .relay = relays,
    .directory = directories, .port = part_listen(p), .block = x->scenario->block_bytes, .outside = x->scenario->mode == MODE_NETWORK,
    .upload = kind == COMMAND_RELAY ? g->relay.bandwidth : g->upload, .download = g->download, .ports = ports, .port_count = ports_for(x, who, kind, ports)
  };
  lab_process *started = adapter_start(p->adapter, kind, &v, &x->limits, x->scenario->strict_isolation, p->log, why);

  lab_free(relays);
  lab_free(directories);

  return started;
}

static void remember_usage(part *p, lab_process *process) {
  process_usage u = process_measure(process);

  p->processor += u.processor;
  p->most_memory = u.most_memory > p->most_memory ? u.most_memory : p->most_memory;
  p->most_files = u.most_files > p->most_files ? u.most_files : p->most_files;
}

static void drop(part *p, lab_process **process) {
  if (*process != NULL) {
    remember_usage(p, *process);
    process_free(*process);
    *process = NULL;
  }
}

/* The last line of what a program said, for the report */
static void last_words(part *p, lab_process *process) {
  size_t len = 0u;
  char *text = process_output(process, &len);

  while (len > 0u && (text[len - 1u] == '\n' || text[len - 1u] == ' ')) {
    text[--len] = '\0';
  }

  char *line = strrchr(text, '\n');

  (void)lab_format(p->said, sizeof(p->said), "%.150s", line != NULL ? line + 1 : text);
  lab_clean(p->said);
  lab_free(text);
}

static void start_model(experiment *x, uint32_t who) {
  part *p = &x->parts[who];
  const lab_group *g = group_at(x, who);
  peer_plan plan = { &x->object, g->behaviour, g->misbehaves, g->upload, x->scenario->seed + who, g->defects };

  if (HAS_ROLE(g->roles, ROLE_RELAY)) {
    p->meeting = relay_start(&g->relay, g->behaviour, p->port, plan.seed);
  } else if (HAS_ROLE(g->roles, ROLE_DIRECTORY)) {
    p->meeting = directory_start(g->behaviour, p->port, plan.seed);
  } else if (p->serves) {
    p->peer = peer_serve(&plan, p->port);
  } else {
    uint16_t *ports = (uint16_t *)lab_alloc(x->count, sizeof(uint16_t));
    uint32_t count = 0u;

    for (uint32_t i = 0u; i < x->count; ++i) {
      if (x->parts[i].serves && !group_at(x, i)->hidden) {
        ports[count++] = reach(x, p->group, i);
      }
    }

    p->caller = caller_start(&plan, ports, count);
    lab_free(ports);
  }

  p->state = PART_WORKING;
}

static void begin_job(experiment *x, uint32_t who) {
  part *p = &x->parts[who];
  char why[256] = "";

  if (p->serves) {
    p->job = run_command(x, who, COMMAND_SHARE, NULL, why);
  } else if (p->fetches) {
    if (p->link == NULL) {
      p->link = link_for(x, who);
    }

    p->job = run_command(x, who, COMMAND_FETCH, p->link, why);
  } else {
    p->state = PART_WORKING;

    return;
  }

  if (p->job == NULL) {
    lab_die("%s", why);
  }

  p->state = PART_WORKING;
}

uint16_t part_listen(const part *p) { return p->inside != 0u ? p->inside : p->port; }

void part_start(experiment *x, uint32_t who) {
  part *p = &x->parts[who];
  char why[256] = "";

  if (p->state != PART_WAITING && p->state != PART_DOWN) {
    return;
  }

  if (!p->is_model && group_at(x, who)->hidden && !is_relay(x, who) && !is_directory(x, who) && p->gate == NULL) {
    p->inside = net_free_port();
    p->gate = gate_new(p->port);
  }

  int again = p->state == PART_DOWN;

  p->ready = 0;
  p->restarts += (uint32_t)again;
  p->started_at = again ? p->started_at : lab_now_us();
  experiment_event(x, again ? "participant.restarted" : "participant.started", who, p->restarts, 0u);

  if (p->is_model) {
    start_model(x, who);

    return;
  }

  command_kind kind = is_relay(x, who) ? COMMAND_RELAY : is_directory(x, who) ? COMMAND_DIRECTORY : COMMAND_DAEMON;

  if (kind == COMMAND_DAEMON && !adapter_can(p->adapter, COMMAND_DAEMON)) {
    begin_job(x, who);

    return;
  }

  p->daemon = run_command(x, who, kind, NULL, why);

  if (p->daemon == NULL) {
    lab_die("%s", why);
  }

  p->state = PART_STARTING;
  p->retry_at = lab_now_us() + READY_TIME;
}

static void stop_model(experiment *x, part *p) {
  if (p->peer != NULL) {
    peer_counts c = peer_stop(p->peer);

    x->peers.greetings += c.greetings;
    x->peers.refused += c.refused;
    x->peers.blocks += c.blocks;
    x->peers.spoiled += c.spoiled;
    x->peers.foreign += c.foreign;
    x->peers.foreign_served += c.foreign_served;
    p->peer = NULL;
  }

  if (p->caller != NULL) {
    peer_counts c = caller_stop(p->caller);

    x->callers.requests += c.requests;
    x->callers.refused += c.refused;
    x->callers.foreign += c.foreign;
    x->callers.foreign_served += c.foreign_served;
    x->callers.wrong_blocks += c.wrong_blocks;
    x->callers.blocks += c.blocks;
    p->caller = NULL;
  }

  if (p->meeting != NULL) {
    meeting_counts c = meeting_stop(p->meeting);

    x->meetings.joins += c.joins;
    x->meetings.paired += c.paired;
    x->meetings.refused += c.refused;
    x->meetings.bytes += c.bytes;
    x->meetings.invalid += c.invalid;
    x->meetings.records += c.records;
    x->meetings.sessions_most = c.sessions_most > x->meetings.sessions_most ? c.sessions_most : x->meetings.sessions_most;
    p->meeting = NULL;
  }
}

void part_stop(experiment *x, uint32_t who, int crash) {
  part *p = &x->parts[who];
  char why[256] = "";

  if (p->state == PART_GONE || p->state == PART_WAITING) {
    return;
  }

  if (p->state != PART_DOWN) {
    experiment_event(x, crash ? "participant.crashed" : "participant.stopped", who, 0u, 1u);
  }

  /* The one that serves goes first */
  if (p->job != NULL) {
    if (crash || (p->daemon != NULL && !p->serves)) {
      process_kill(p->job);
    } else {
      (void)process_stop(p->job, STOP_TIME);
    }

    drop(p, &p->job);
  }

  if (p->daemon != NULL) {
    if (crash) {
      process_kill(p->daemon);
    } else {
      (void)process_stop(p->daemon, STOP_TIME);
    }

    drop(p, &p->daemon);
  }

  if (!p->is_model && !crash && adapter_can(p->adapter, COMMAND_STOP)) {
    lab_process *last = run_command(x, who, COMMAND_STOP, NULL, why);

    if (last != NULL) {
      (void)process_wait(last, 5u * LAB_SECOND);
      process_free(last);
    }
  }

  stop_model(x, p);
  gate_free(p->gate);
  p->gate = NULL;
  p->state = PART_DOWN;
}

static void note_end(experiment *x, uint32_t who, lab_process *process, const char *what) {
  part *p = &x->parts[who];
  process_state state = process_look(process);

  last_words(p, process);

  if (state == PROCESS_OVER_LIMIT) {
    p->over_limit++;
    experiment_event(x, "limit.exceeded", who, (uint64_t)process_status(process), 2u);
  } else if (state == PROCESS_CRASHED) {
    p->crashes++;
    experiment_event(x, what, who, (uint64_t)process_status(process), 2u);
  }
}

/* Where the copy is. A program that prints the path may have chosen another name than the usual. */
static void find_copy(experiment *x, part *p, const char *said, char path[LAB_PATH_BYTES]) {
  const char *end = said + strlen(said);

  lab_join(path, p->output, x->object.name);

  while (end > said && end[-1] == '\n') {
    --end;
  }

  const char *line = end;

  while (line > said && line[-1] != '\n') {
    --line;
  }

  size_t len = strlen(p->output);

  if (strncmp(line, p->output, len) == 0 && line[len] == '/' && memchr(line + len + 1u, '/', (size_t)(end - line) - len - 1u) == NULL && end - line < (long)LAB_PATH_BYTES) {
    (void)lab_format(path, LAB_PATH_BYTES, "%.*s", (int)(end - line), line);
  }
}

/* Compares the copy at the moment it is complete */
static void finished(experiment *x, uint32_t who, const char *said) {
  part *p = &x->parts[who];
  char path[LAB_PATH_BYTES];

  p->done_at = lab_now_us();
  p->state = PART_DONE;

  if (x->scenario->external[0] == '\0') {
    find_copy(x, p, said, path);
    p->wrong = !lab_same_file(path, x->object_file);
  }

  experiment_event(x, p->wrong ? "integrity.violated" : "transfer.complete", who, x->object.size, p->wrong ? 2u : 0u);
}

static void look_at_job(experiment *x, uint32_t who) {
  part *p = &x->parts[who];
  process_state state = process_look(p->job);

  if (state == PROCESS_RUNNING) {
    return;
  }

  note_end(x, who, p->job, "participant.crash");

  int ok = state == PROCESS_EXITED && process_status(p->job) == 0;
  size_t len = 0u;
  char *said = process_output(p->job, &len);

  drop(p, &p->job);

  if (p->fetches && ok) {
    finished(x, who, said);
  } else if (!ok || (p->serves && adapter_stays(p->adapter, COMMAND_SHARE))) {
    p->failures++;
    p->retry_at = lab_now_us() + RETRY;
    p->state = PART_STARTING;
  }

  lab_free(said);
}

void part_look(experiment *x, uint32_t who) {
  part *p = &x->parts[who];
  uint64_t now = lab_now_us();

  if (p->state == PART_WAITING) {
    const lab_group *g = group_at(x, who);
    uint64_t due = g->start + (g->spread > 0u ? g->spread * (who - g->first) / g->count : 0u);

    if (now - x->begun >= due) {
      part_start(x, who);
    }

    return;
  }

  if (p->state == PART_DOWN || p->state == PART_GONE) {
    return;
  }

  if (p->caller != NULL && p->state == PART_WORKING && caller_state(p->caller) != 0) {
    p->wrong = caller_state(p->caller) == 2;
    p->done_at = now;
    p->state = PART_DONE;
    experiment_event(x, p->wrong ? "integrity.violated" : "transfer.complete", who, x->object.size, p->wrong ? 2u : 0u);
  }

  if (p->daemon != NULL && process_look(p->daemon) != PROCESS_RUNNING) {
    note_end(x, who, p->daemon, "participant.crash");
    drop(p, &p->daemon);

    if (p->job != NULL) {
      process_kill(p->job);
      drop(p, &p->job);
    }

    /* It ended by itself, which is a failure even with a status of 0 */
    p->failures++;
    p->state = p->state == PART_DONE ? PART_DONE : PART_DOWN;

    return;
  }

  if (p->state == PART_STARTING && p->daemon != NULL && !p->ready) {
    char *line = process_wait_line(p->daemon, adapter_ready(p->adapter, is_relay(x, who) ? COMMAND_RELAY : is_directory(x, who) ? COMMAND_DIRECTORY : COMMAND_DAEMON), 0u);

    if (line != NULL) {
      p->ready = 1;
      begin_job(x, who);
    } else if (now >= p->retry_at) {
      last_words(p, p->daemon);
      p->failures++;
      p->retry_at = now + READY_TIME;
    }

    lab_free(line);
  } else if (p->state == PART_STARTING && now >= p->retry_at) {
    begin_job(x, who);
  }

  if (p->job != NULL) {
    if (p->serves && p->shared == NULL) {
      p->shared = process_wait_line(p->job, adapter_ready(p->adapter, COMMAND_SHARE), 0u);
    }

    look_at_job(x, who);
  }
}
