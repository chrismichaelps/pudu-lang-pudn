/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * One experiment with real programs, from an empty folder to a report.
 */
#include <string.h>
#include <sys/stat.h>

#include "digest.h"
#include "experiment.h"

#define LOOK_EVERY 5000u
#define SHARE_TIME (60u * LAB_SECOND)

static int waiting(const experiment *x) {
  int left = x->planned_count > 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    left |= x->parts[i].fetches && x->parts[i].state != PART_DONE;
    left |= x->parts[i].state == PART_WAITING;
  }

  return left;
}

/* An attacker has no end of its own, and the rest may be done before it began */
static int only_attacks(const lab_scenario *s) {
  for (uint32_t i = 0u; i < s->group_count; ++i) {
    if ((s->groups[i].roles & ROLES_FETCHING) != 0u && !behaviour_make(s->groups[i].behaviour)->hostile) {
      return 0;
    }
  }

  return 1;
}

static int prepare_parts(experiment *x, char why[256]) {
  const lab_scenario *s = x->scenario;

  x->count = s->node_count;
  x->parts = (part *)lab_alloc(x->count, sizeof(part));
  x->proxies = (lab_proxy **)lab_alloc((size_t)s->group_count * x->count, sizeof(*x->proxies));

  for (uint32_t g = 0u; g < s->group_count; ++g) {
    int model = strcmp(s->groups[g].implementation, "model") == 0;

    if (model && s->mode == MODE_PROCESS) {
      (void)lab_format(why, 256u, "%s is a model, which the process mode does not run; use the mixed mode", s->groups[g].name);

      return -1;
    }

    if (!model && (x->adapters[g] = adapter_load(x->options, s->groups[g].implementation, why)) == NULL) {
      return -1;
    }
  }

  for (uint32_t i = 0u; i < x->count; ++i) {
    part *p = &x->parts[i];

    p->group = scenario_group_of(s, i);

    const lab_group *g = &s->groups[p->group];
    const behaviour *acts = behaviour_make(g->behaviour);
    char leaf[32];

    p->is_model = x->adapters[p->group] == NULL;
    p->adapter = x->adapters[p->group];
    p->serves = HAS_ROLE(g->roles, ROLE_PRODUCER) || (p->is_model && acts->claims_all && (g->roles & ROLES_FETCHING) != 0u);
    p->fetches = !p->serves && (g->roles & ROLES_FETCHING) != 0u && !acts->hostile;
    p->port = net_free_port();
    (void)lab_format(leaf, sizeof(leaf), "node-%u", i);
    lab_join(p->folder, x->options->folder, leaf);
    lab_join(p->output, p->folder, "out");
    lab_join(p->input, p->folder, x->object.name);
    (void)lab_format(leaf, sizeof(leaf), "node-%u.log", i);
    lab_join(p->log, x->options->folder, leaf);

    if (!p->is_model && lab_make_folder(p->folder) != 0) {
      (void)lab_format(why, 256u, "the folder of participant %u cannot be made", i);

      return -1;
    }

    if (!p->is_model) {
      uint64_t held = g->storage.capacity;
      char volume_why[256] = "";

      for (uint32_t f = 0u; held == 0u && f < s->fault_count; ++f) {
        int named = s->faults[f].group[0] == '\0' || scenario_group(s, s->faults[f].group) == (int)p->group;

        if (s->faults[f].action == FAULT_FILL_STORAGE && named) {
          held = s->object_bytes * 2u + 1024u * 1024u;
        }
      }

      if (held > 0u && volume_open(p->folder, held, volume_why) == 0) {
        p->volume = 1;
      } else if (lab_make_folder(p->output) != 0) {
        (void)lab_format(why, 256u, "the folder of participant %u cannot be made", i);

        return -1;
      }
    }

    if (!p->is_model && p->serves && lab_copy_file(x->object_file, p->input) != 0) {
      (void)lab_format(why, 256u, "the folder of participant %u cannot be made", i);

      return -1;
    }

    if (!p->is_model && acts->hostile) {
      (void)lab_format(why, 256u, "%s cannot be %s: only the laboratory's own peers misbehave", g->name, BEHAVIOUR_NAMES[g->behaviour]);

      return -1;
    }
  }

  return 0;
}

static int prepare_object(experiment *x, char why[256]) {
  const lab_scenario *s = x->scenario;
  lab_random random = lab_random_from(s->seed, "object");
  uint8_t *data = (uint8_t *)lab_alloc(s->object_bytes + 1u, 1u);

  lab_random_fill(&random, data, s->object_bytes);
  object_make(&x->object, "object.bin", data, s->object_bytes, (uint32_t)s->block_bytes);
  object_link(&x->object, &x->link);
  lab_join(x->object_file, x->options->folder, "object.bin");
  lab_join(x->descriptor, x->options->folder, "object.pudn");

  if (lab_write_file(x->object_file, data, s->object_bytes, 0600u) != 0 || lab_write_file(x->descriptor, x->object.descriptor.data, x->object.descriptor.len, 0600u) != 0) {
    (void)lab_format(why, 256u, "the object cannot be written");

    return -1;
  }

  return 0;
}

static int same_layout(const wire_object *a, const wire_object *b) {
  int same = a->size == b->size && a->count == b->count;

  for (uint32_t i = 0u; same && i < a->count; ++i) {
    same = a->blocks[i].offset == b->blocks[i].offset && a->blocks[i].length == b->blocks[i].length;
  }

  return same;
}

/* The link comes from a program that shares */
static int adopt_link(experiment *x, const part *p, char why[256]) {
  char *link_text = strstr(p->shared, "pudn://");
  wire_link link;
  char reason[160] = "";

  if (link_text == NULL) {
    return 0;
  }

  link_text[strcspn(link_text, " \r\n")] = '\0';

  if (link_read(link_text, &link, reason) != 0) {
    (void)lab_format(why, 256u, "%s printed a link that breaks the specification: %s", p->adapter->name, reason);

    return -1;
  }

  if (strcmp(link.root, x->object.root) != 0) {
    (void)lab_format(why, 256u, "%s found another root than the laboratory for the same bytes", p->adapter->name);

    return -1;
  }

  if (strcmp(link.meta, x->object.meta) != 0) {
    wire_session session;
    wire_object theirs;
    uint64_t deadline = lab_now_us() + 10u * LAB_SECOND;
    int fd = net_connect(part_listen(p), deadline);
    int rc = fd >= 0 && session_call(&session, fd, link.root, CAPS_PLAIN | CAP_PACKED, NULL, deadline) == 0 ? session_descriptor(&session, &link, &theirs, deadline, reason) : -1;

    net_close(fd);

    if (rc != 0) {
      (void)lab_format(why, 256u, "%s did not give the descriptor of its own link: %s", p->adapter->name, reason);

      return -1;
    }

    /* Compares the places of the blocks */
    if (!same_layout(&theirs, &x->object)) {
      object_free(&theirs);
      (void)lab_format(why, 256u, "%s describes the same bytes with other lengths", p->adapter->name);

      return -1;
    }

    theirs.data = x->object.data;
    x->object.data = NULL;
    object_free(&x->object);
    x->object = theirs;
    (void)lab_write_file(x->descriptor, theirs.descriptor.data, theirs.descriptor.len, 0600u);
  }

  object_link(&x->object, &x->link);

  return 0;
}

/* First the places to meet, then those who share, and the rest when their time comes */
static int start_first(experiment *x, char why[256]) {
  uint64_t deadline = lab_now_us() + SHARE_TIME;
  int adopted = 0;

  for (uint32_t pass = 0u; pass < 2u; ++pass) {
    for (uint32_t i = 0u; i < x->count; ++i) {
      const lab_group *g = &x->scenario->groups[x->parts[i].group];
      int meets = HAS_ROLE(g->roles, ROLE_RELAY) || HAS_ROLE(g->roles, ROLE_DIRECTORY);

      if ((pass == 0u && meets) || (pass == 1u && x->parts[i].serves && !x->parts[i].is_model && g->start == 0u)) {
        part_start(x, i);
      }
    }

    for (int left = 1; left != 0;) {
      left = 0;

      for (uint32_t i = 0u; i < x->count; ++i) {
        part *p = &x->parts[i];

        if (p->state == PART_WAITING || p->is_model) {
          continue;
        }

        part_look(x, i);

        int sharing = p->serves && p->shared == NULL;

        left |= p->state == PART_STARTING || sharing;

        if (p->state == PART_DOWN || (p->failures > 2u && sharing)) {
          (void)lab_format(why, 256u, "%s did not start: %s", p->adapter->name, p->said);

          return -1;
        }
      }

      if (platform_cancelled() || lab_now_us() > deadline) {
        (void)lab_format(why, 256u, platform_cancelled() ? "it was cancelled" : "the programs were not ready in time");

        return -1;
      }

      lab_sleep_us(LOOK_EVERY);
    }
  }

  for (uint32_t i = 0u; i < x->count && !adopted; ++i) {
    if (x->parts[i].shared != NULL && strstr(x->parts[i].shared, "pudn://") != NULL) {
      adopted = 1;

      if (adopt_link(x, &x->parts[i], why) != 0) {
        return -1;
      }
    }
  }

  return 0;
}

static void watch(experiment *x) {
  uint64_t look = LOOK_EVERY + x->count * 20u;
  int attacks = only_attacks(x->scenario);

  x->begun = lab_now_us();

  for (;;) {
    experiment_faults(x);

    for (uint32_t i = 0u; i < x->count; ++i) {
      part_look(x, i);
    }

    int stays = x->scenario->category == CATEGORY_LONG;

    if (platform_cancelled() || lab_now_us() - x->begun >= x->scenario->timeout || (!waiting(x) && !attacks && !stays)) {
      return;
    }

    lab_sleep_us(look);
  }
}

static void clear(experiment *x) {
  for (uint32_t i = 0u; i < x->count; ++i) {
    if (x->parts[i].denied) {
      (void)chmod(x->parts[i].output, 0700);
    }

    if (x->parts[i].filled) {
      volume_empty(x->parts[i].output);
    }

    if (x->parts[i].volume) {
      volume_close(x->parts[i].folder);
    }

    lab_free(x->parts[i].link);
    lab_free(x->parts[i].shared);

    if (x->parts[i].folder[0] != '\0') {
      (void)lab_remove_tree(x->parts[i].folder);
    }
  }

  (void)lab_remove_tree(x->object_file);

  for (uint32_t g = 0u; g < LAB_GROUPS; ++g) {
    adapter_free(x->adapters[g]);
  }

  strokes_clear(&x->strokes);
  lab_free(x->planned);
  lab_free(x->parts);
  lab_free(x->proxies);
  object_free(&x->object);
}

static int enter_walls(experiment *x) {
  const lab_link *l = scenario_line(x->scenario, 0u, 0u);
  char why[256] = "";

  /* Where a command cannot be put behind walls by words before it, the laboratory goes behind them itself */
  if (x->scenario->strict_isolation && isolation_strict(why) != 0) {
    result_check(x->result, "isolation", CHECK_UNSUPPORTED, EVIDENCE_PROCESS, "%s", why);

    return -1;
  }

  if (!x->scenario->native_network) {
    return 0;
  }

  if (isolation_enter(why) != 0 || isolation_network(l->latency, l->jitter, l->loss, l->bandwidth, why) != 0) {
    result_check(x->result, "network of the system", CHECK_UNSUPPORTED, EVIDENCE_PROCESS, "%s", why);

    return -1;
  }

  return 0;
}

/* A program that broke down before anything began is at fault itself, and not the environment */
static void blame(experiment *x) {
  uint32_t crashes = 0u;
  uint32_t over = 0u;

  for (uint32_t i = 0u; i < x->count; ++i) {
    crashes += x->parts[i].crashes;
    over += x->parts[i].over_limit;
    part_stop(x, i, 0);
  }

  if (over > 0u) {
    result_check(x->result, INVARIANT_NAMES[INVARIANT_LIMITS], CHECK_FAILED, EVIDENCE_PROCESS, "%u programs were ended for using more than allowed, before anything began", over);
  }

  if (crashes > 0u) {
    result_check(x->result, INVARIANT_NAMES[INVARIANT_ALIVE], CHECK_FAILED, EVIDENCE_PROCESS, "%u programs crashed before anything began", crashes);
  }
}

void real_run(const lab_scenario *s, const real_options *options, lab_result *r) {
  char path[LAB_PATH_BYTES];
  char digest[65];
  char why[256] = "";
  experiment *x = (experiment *)lab_alloc(1u, sizeof(*x));

  if (s->mode == MODE_NETWORK && !options->allow_network) {
    result_check(r, "permission", CHECK_NOT_EXECUTED, EVIDENCE_NETWORK, "it leaves this computer, which needs --allow-network");
    lab_free(x);

    return;
  }

  x->scenario = s;
  x->options = options;
  x->result = r;
  x->fault_random = lab_random_from(s->seed, "faults");
  x->limits = (process_limits){ s->limits.memory, s->limits.processor, s->limits.open_files, s->limits.file_bytes, s->limits.output };

  if (enter_walls(x) != 0) {
    lab_free(x);

    return;
  }

  lab_join(path, options->folder, "processes");
  process_ledger(path);
  lab_join(path, options->folder, "events.csv");
  x->trace = trace_new(path, options->trace_lines, s->id);
  x->escaped = process_escaped_count();
  x->opened = lab_now_us();
  x->begun = x->opened;

  int ready = prepare_object(x, why) == 0 && prepare_parts(x, why) == 0;

  if (ready) {
    experiment_lines(x);
    ready = start_first(x, why) == 0;
  }

  if (ready) {
    watch(x);
  } else {
    result_check(r, "prepared", platform_cancelled() ? CHECK_NOT_EXECUTED : CHECK_ENVIRONMENT, EVIDENCE_PROCESS, "%s", why);
  }

  if (ready) {
    experiment_judge(x, platform_cancelled());
  } else {
    blame(x);
  }

  for (uint32_t i = 0u; x->proxies != NULL && i < s->group_count * x->count; ++i) {
    proxy_free(x->proxies[i]);
  }

  trace_end(x->trace, digest);
  result_set(r, "trace", json_text(digest));
  clear(x);
  lab_free(x);
}
