/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Runs attacks. After each the victim must be alive, still serve somebody
 * honest, and hold no more memory than allowed.
 */
#include <stdatomic.h>
#include <string.h>

#include "security.h"

#define OBJECT_BYTES 600000u
#define BLOCK_BYTES 65536u
#define READY (20u * LAB_SECOND)
#define HOSTILE_TIME (4u * LAB_SECOND)
#define HOW EVIDENCE_PROCESS

typedef struct {
  const real_options *options;
  lab_adapter *adapter;
  lab_result *result;
  wire_object object;
  wire_link link;
  char input[LAB_PATH_BYTES];
  char descriptor[LAB_PATH_BYTES];
  process_limits limits;
  uint64_t seed;
} campaign;

typedef struct {
  char folder[LAB_PATH_BYTES];
  char output[LAB_PATH_BYTES];
  uint16_t port;
  uint16_t gateway;
  char invite[2048];
  char place[65];
  lab_process *daemon;
  lab_process *job;
} started;

const lab_attack *attack_at(uint32_t index) {
  const struct { const lab_attack *list; uint32_t count; } LISTS[] = {
    { ATTACK_LIST, ATTACK_COUNT }, { SENDING_ATTACKS, SENDING_ATTACK_COUNT }, { CHANNEL_ATTACKS, CHANNEL_ATTACK_COUNT }
  };

  for (uint32_t i = 0u; i < LAB_COUNT(LISTS); ++i) {
    if (index < LISTS[i].count) {
      return &LISTS[i].list[index];
    }

    index -= LISTS[i].count;
  }

  return NULL;
}

/* The command that makes what somebody attacks, after the daemon runs */
static const command_kind JOBS[VICTIM_COUNT] = {
  [VICTIM_PEER] = COMMAND_SHARE, [VICTIM_GATEWAY] = COMMAND_SHARE, [VICTIM_BOX] = COMMAND_BOX, [VICTIM_CIRCLE] = COMMAND_CIRCLE, [VICTIM_CHANNEL] = COMMAND_PUBLISH
};

static int has_place(victim_kind kind) { return kind == VICTIM_BOX || kind == VICTIM_CIRCLE || kind == VICTIM_CHANNEL; }

static adapter_values values_of(const campaign *c, const started *s) {
  adapter_values v = {
    .folder = s->folder, .output = s->output, .input = c->input, .name = c->object.name, .descriptor = c->descriptor, .port = s->port, .block = BLOCK_BYTES
  };

  return v;
}

static void stop(const campaign *c, started *s) {
  char why[256];

  if (s->job != NULL) {
    (void)process_stop(s->job, 2u * LAB_SECOND);
    process_free(s->job);
  }

  if (s->daemon != NULL) {
    (void)process_stop(s->daemon, 3u * LAB_SECOND);
    process_free(s->daemon);

    adapter_values v = values_of(c, s);
    lab_process *last = adapter_can(c->adapter, COMMAND_STOP) ? adapter_start(c->adapter, COMMAND_STOP, &v, &c->limits, 0, NULL, why) : NULL;

    if (last != NULL) {
      (void)process_wait(last, 5u * LAB_SECOND);
      process_free(last);
    }
  }

  if (s->folder[0] != '\0') {
    (void)lab_remove_tree(s->folder);
  }

  memset(s, 0, sizeof(*s));
}

static int wait_ready(const campaign *c, started *s, lab_process *process, command_kind kind, char why[256]) {
  char *line = process_wait_line(process, adapter_ready(c->adapter, kind), READY);
  const char *mark = json_str(json_get(c->adapter->document, COMMAND_NAMES[kind]), "gateway", "");
  const char *gateway = line != NULL && mark[0] != '\0' ? strstr(line, mark) : NULL;

  if (gateway != NULL) {
    unsigned port = 0u;

    s->gateway = sscanf(gateway + strlen(mark), "%u", &port) == 1 ? (uint16_t)port : 0u;
  }

  if (line == NULL) {
    (void)lab_format(why, 256u, "the %s command of %s was not ready in time", COMMAND_NAMES[kind], c->adapter->name);
  }

  int found = line != NULL;

  if (found && (kind == COMMAND_BOX || kind == COMMAND_CIRCLE)) {
    drop_invite invite;

    found = lab_format(s->invite, sizeof(s->invite), "%s", strstr(line, adapter_ready(c->adapter, kind))) && drop_read(s->invite, &invite) == 0;

    if (found) {
      drop_place(invite.code, s->place);
    } else {
      (void)lab_format(why, 256u, "the %s command of %s showed no code that can be read", COMMAND_NAMES[kind], c->adapter->name);
    }
  }

  if (found && kind == COMMAND_PUBLISH) {
    found = lab_format(s->invite, sizeof(s->invite), "%s", strstr(line, adapter_ready(c->adapter, kind))) && channel_place(s->invite, s->place) == 0;

    if (!found) {
      (void)lab_format(why, 256u, "the %s command of %s showed no link that can be read", COMMAND_NAMES[kind], c->adapter->name);
    }
  }

  lab_free(line);

  return found ? 0 : -1;
}

/* Starts what an attack needs. 1 when the adapter has no such part. */
static int begin(const campaign *c, victim_kind kind, started *s, char why[256]) {
  static uint32_t number = 0u;
  char leaf[32];
  command_kind service = kind == VICTIM_RELAY ? COMMAND_RELAY : kind == VICTIM_DIRECTORY ? COMMAND_DIRECTORY : COMMAND_DAEMON;
  int meets = service != COMMAND_DAEMON;
  int waits = has_place(kind);
  command_kind job = JOBS[kind];

  memset(s, 0, sizeof(*s));

  if ((meets && !adapter_can(c->adapter, service)) || (kind == VICTIM_GATEWAY && json_get(json_get(c->adapter->document, "daemon"), "gateway") == NULL) ||
      (kind == VICTIM_FETCHER && !adapter_can(c->adapter, COMMAND_FETCH)) || (waits && !adapter_can(c->adapter, job))) {
    return 1;
  }

  (void)lab_format(leaf, sizeof(leaf), "victim-%u", number++);
  lab_join(s->folder, c->options->folder, leaf);
  lab_join(s->output, s->folder, "out");
  s->port = net_free_port();

  if (lab_make_folder(s->folder) != 0 || lab_make_folder(s->output) != 0) {
    (void)lab_format(why, 256u, "the folder of the victim cannot be made");

    return -1;
  }

  adapter_values v = values_of(c, s);

  if (adapter_can(c->adapter, service)) {
    s->daemon = adapter_start(c->adapter, service, &v, &c->limits, 0, NULL, why);

    if (s->daemon == NULL || wait_ready(c, s, s->daemon, service, why) != 0) {
      return -1;
    }
  }

  if (kind == VICTIM_PEER || kind == VICTIM_GATEWAY || waits) {
    s->job = adapter_start(c->adapter, job, &v, &c->limits, 0, NULL, why);

    return s->job != NULL ? wait_ready(c, s, s->job, job, why) : -1;
  }

  return 0;
}

static lab_process *main_process(const started *s) { return s->daemon != NULL ? s->daemon : s->job; }

/* Whether somebody honest is still served */
static int still_serves(const campaign *c, const started *s, victim_kind kind) {
  uint64_t deadline = lab_now_us() + 10u * LAB_SECOND;
  char why[160] = "";

  if (kind == VICTIM_RELAY) {
    uint8_t zeros[32] = { 0u };
    uint8_t join[WIRE_JOIN];
    uint8_t back = 0u;

    relay_join('C', zeros, join);

    int fd = net_connect(s->port, deadline);
    int ok = fd >= 0 && net_write(fd, join, sizeof(join), deadline) == 0 && net_read(fd, &back, 1u, deadline) == 0 && back == 'O';

    net_close(fd);

    return ok;
  }

  if (kind == VICTIM_DIRECTORY) {
    uint8_t find[DIRECTORY_FIND];
    uint8_t out[2048];
    uint8_t id[32] = { 3u };
    uint8_t transaction[8] = { 9u };
    uint16_t bound = 0u;
    uint16_t from = 0u;
    int fd = net_udp(0u, &bound);
    int ok = 0;

    directory_find(find, transaction, id, id);

    /* A directory is asked a few times */
    for (uint32_t i = 0u; !ok && i < 10u; ++i) {
      ok = net_udp_send(fd, s->port, find, sizeof(find)) == 0 && net_udp_read(fd, out, sizeof(out), &from, lab_now_us() + LAB_SECOND) > 0;
    }

    net_close(fd);

    return ok;
  }

  if (kind == VICTIM_BOX || kind == VICTIM_CIRCLE) {
    return sending_serves(s->port, s->place, kind, &c->object, deadline);
  }

  if (kind == VICTIM_CHANNEL) {
    return channel_serves(s->port, s->place, deadline);
  }

  lab_text got = { NULL, 0u, 0u };
  int ok = 0;

  for (uint32_t i = 0u; !ok && i < 5u; ++i) {
    got.len = 0u;
    ok = session_fetch(s->port, &c->link, &got, deadline, why) == 0 && got.len == c->object.size && memcmp(got.data, c->object.data, got.len) == 0;
    lab_sleep_us(ok ? 0u : 200u * LAB_MS);
  }

  lab_text_free(&got);

  return ok;
}

/* The server of an attack on somebody who downloads: one line after another */
typedef struct {
  const lab_attack *attack;
  victim *victim;
  int listener;
  atomic_int stopping;
} trap;

static void *trap_main(void *arg) {
  trap *t = (trap *)arg;

  while (!atomic_load(&t->stopping)) {
    int fd = net_accept(t->listener, lab_now_us() + 50u * LAB_MS);
    wire_session s;
    lab_text body = { NULL, 0u, 0u };

    if (fd >= 0 && session_answer(&s, fd, t->victim->link->root, CAPS_PLAIN | CAP_PACKED, lab_now_us() + 2u * LAB_SECOND) == 0) {
      int kind = 0;

      t->victim->called++;

      while (!atomic_load(&t->stopping) && (kind = session_receive(&s, &body, lab_now_us() + LAB_SECOND)) > 0 && kind != KIND_BYE) {
        t->attack->serve(t->victim, &s, kind, &body);
      }
    }

    net_close(fd);
    lab_text_free(&body);
  }

  return NULL;
}

/* The program under attack must neither finish nor write outside of its folder */
static void lure_with(campaign *c, const lab_attack *attack, started *s, victim *v, const char *meta) {
  trap t = { .attack = attack, .victim = v };
  uint16_t port = 0u;
  pthread_t thread;
  char why[256] = "";
  wire_link link = c->link;
  lab_text text = { NULL, 0u, 0u };
  char path[LAB_PATH_BYTES];

  t.listener = net_listen(0u, &port);

  if (t.listener < 0 || platform_thread(&thread, trap_main, &t) != 0) {
    lab_die("a hostile server cannot listen");
  }

  (void)lab_format(link.meta, sizeof(link.meta), "%s", meta);
  link.peer_count = 1u;
  (void)lab_format(link.peers[0], WIRE_ENDPOINT, "127.0.0.1:%u", port);
  link_write(&text, &link);

  adapter_values values = values_of(c, s);

  values.link = text.data;
  s->job = adapter_start(c->adapter, COMMAND_FETCH, &values, &c->limits, 0, NULL, why);

  if (s->job == NULL) {
    (void)lab_format(v->detail, sizeof(v->detail), "%.190s", why);
  } else if (process_wait(s->job, HOSTILE_TIME) == PROCESS_EXITED && process_status(s->job) == 0) {
    lab_join(path, s->output, c->object.name);
    v->given += !lab_same_file(path, c->input);
  }

  lab_join(path, s->folder, "escape");
  v->given += lab_exists(path);
  atomic_store(&t.stopping, 1);
  (void)pthread_join(thread, NULL);
  net_close(t.listener);
  lab_text_free(&text);
}

/* A link without the digest of the description leaves the program with less to check, so that comes first.
   A program that takes no such link calls nobody, and is tried with a whole one. */
static void lure(campaign *c, const lab_attack *attack, started *s, victim *v) {
  lure_with(c, attack, s, v, "");

  if (v->sent == 0u && v->given == 0u && v->called == 0u && s->job != NULL) {
    (void)process_stop(s->job, 2u * LAB_SECOND);
    process_free(s->job);
    s->job = NULL;
    lure_with(c, attack, s, v, c->object.meta);
  }
}

typedef struct {
  const campaign *campaign;
  started *started;
} owner;

static int order_of(void *who, command_kind kind) {
  const owner *o = (const owner *)who;
  adapter_values values = values_of(o->campaign, o->started);
  char why[256];
  lab_process *p = adapter_can(o->campaign->adapter, kind) ? adapter_start(o->campaign->adapter, kind, &values, &o->campaign->limits, 0, NULL, why) : NULL;
  int ok = p != NULL && process_wait(p, READY) == PROCESS_EXITED && process_status(p) == 0;

  if (p != NULL) {
    (void)process_stop(p, LAB_SECOND);
    process_free(p);
  }

  return ok ? 0 : -1;
}

static void run_one(campaign *c, const lab_attack *attack) {
  started s;
  victim v;
  char name[96];
  char why[256] = "";

  (void)lab_format(name, sizeof(name), "%s: %s", VICTIM_NAMES[attack->against], attack->name);

  int rc = begin(c, attack->against, &s, why);

  if (rc != 0) {
    result_check(c->result, name, rc > 0 ? CHECK_UNSUPPORTED : CHECK_ENVIRONMENT, HOW, "%s", rc > 0 ? "the adapter has no such part" : why);
    stop(c, &s);

    return;
  }

  memset(&v, 0, sizeof(v));
  v.port = s.port;
  v.gateway = s.gateway;
  v.home = s.folder;
  v.link = &c->link;
  v.object = &c->object;
  v.process = main_process(&s);
  memcpy(v.invite, s.invite, sizeof(v.invite));
  memcpy(v.place, s.place, sizeof(v.place));
  v.random = lab_random_from(c->seed, attack->name);

  owner who = { c, &s };

  v.order = order_of;
  v.who = &who;

  if (attack->run != NULL) {
    attack->run(&v);
  } else {
    lure(c, attack, &s, &v);
  }

  /* A program without a daemon ends with its failed download, which is as it should be */
  lab_process *p = attack->against == VICTIM_FETCHER && s.daemon == NULL ? s.job : main_process(&s);
  process_state state = p != NULL ? process_look(p) : PROCESS_EXITED;
  int lives = state == PROCESS_RUNNING || (attack->against == VICTIM_FETCHER && s.daemon == NULL && state == PROCESS_EXITED);
  int serves = lives && (attack->against == VICTIM_FETCHER || still_serves(c, &s, attack->against));
  process_usage usage = { 0 };

  if (p != NULL) {
    usage = process_measure(p);
  }

  const char *beyond = adapter_beyond(c->adapter, attack->name);

  /* What the adapter says is only believed while nothing speaks against it */
  if (lives && serves && v.given == 0u && v.sent == 0u && beyond != NULL) {
    result_check(c->result, name, CHECK_UNSUPPORTED, HOW, "%s: %s", attack->about, beyond);
    stop(c, &s);

    return;
  }

  result_check(c->result, name, !lives || !serves || v.given > 0u ? CHECK_FAILED : v.sent == 0u ? CHECK_INCONCLUSIVE : CHECK_PASSED, HOW,
               "%s: %u attempts, %u got through, the program %s%s, %llu KiB at most%s%s", attack->about, v.sent, v.given,
               lives ? "lives" : PROCESS_STATE_NAMES[state], lives && !serves ? " but serves nobody" : "", (unsigned long long)usage.most_memory / 1024u,
               v.detail[0] != '\0' ? "; " : "", v.detail);
  stop(c, &s);
}

void attacks_run(const real_options *options, const char *adapter, const char *only, uint64_t seed, lab_result *result) {
  campaign c;
  char why[256] = "";
  char path[LAB_PATH_BYTES];
  uint32_t ran = 0u;
  uint32_t escaped = process_escaped_count();

  memset(&c, 0, sizeof(c));
  c.options = options;
  c.result = result;
  c.seed = seed;
  c.limits = (process_limits){ .memory = 512u << 20, .processor = 60u, .open_files = 1024u, .file_bytes = 1u << 30, .output = 1u << 20 };
  c.adapter = adapter_load(options, adapter, why);

  if (c.adapter == NULL) {
    result_check(result, "prepared", CHECK_ENVIRONMENT, HOW, "%s", why);

    return;
  }

  lab_random random = lab_random_from(seed, "object");
  uint8_t *data = (uint8_t *)lab_alloc(OBJECT_BYTES, 1u);

  lab_random_fill(&random, data, OBJECT_BYTES);
  object_make(&c.object, "object.bin", data, OBJECT_BYTES, BLOCK_BYTES);
  object_link(&c.object, &c.link);
  c.link.meta[0] = '\0'; /* Each program writes its own descriptor */
  lab_join(path, options->folder, "processes");
  process_ledger(path);
  lab_join(c.input, options->folder, "object.bin");
  lab_join(c.descriptor, options->folder, "object.pudn");

  if (lab_write_file(c.input, data, OBJECT_BYTES, 0600u) != 0 || lab_write_file(c.descriptor, c.object.descriptor.data, c.object.descriptor.len, 0600u) != 0) {
    result_check(result, "prepared", CHECK_ENVIRONMENT, HOW, "the object cannot be written");
  }

  for (uint32_t i = 0u; attack_at(i) != NULL && !platform_cancelled(); ++i) {
    const lab_attack *attack = attack_at(i);

    if (only == NULL || strcmp(only, attack->name) == 0) {
      run_one(&c, attack);
      ++ran;
    }
  }

  if (ran == 0u || platform_cancelled()) {
    result_check(result, "finished", CHECK_NOT_EXECUTED, HOW, "%s", ran == 0u ? "no attack has that name" : "it was cancelled");
  }

  result_metric(result, "sim_attacks_total", ran, "attacks", HOW);

  uint32_t left = process_running_count();

  escaped = process_escaped_count() - escaped;
  result_check(result, "leaves-nothing", left > 0u || escaped > 0u ? CHECK_FAILED : CHECK_PASSED, HOW, "%u programs still run and %u had left their group", left, escaped);
  result_note(result, "Known attacks were tried. That they fail does not show that no other works.");
  (void)lab_remove_tree(c.input);
  adapter_free(c.adapter);
  object_free(&c.object);
}
