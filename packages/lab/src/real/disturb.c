/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Faults of real programs and of the lines between them. Each kind is an action
 * of a table; one that has no real counterpart is reported, not imitated.
 */
#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "experiment.h"

typedef void (*part_action)(experiment *x, const lab_fault *fault, uint32_t who);

static void stop_part(experiment *x, const lab_fault *f, uint32_t who) { part_stop(x, who, f->action == FAULT_CRASH); }

static void remove_part(experiment *x, const lab_fault *f, uint32_t who) {
  (void)f;
  part_stop(x, who, 0);

  if (x->parts[who].state == PART_DOWN) {
    x->parts[who].state = PART_GONE;
    x->parts[who].fetches = 0;
  }
}

static void restart_part(experiment *x, const lab_fault *f, uint32_t who) {
  (void)f;
  part_start(x, who);
}

/* The files of a participant that hold the object: what it shares, or what it has got so far */
static void each_file(experiment *x, const lab_fault *f, uint32_t who, void (*act)(experiment *, const lab_fault *, const char *)) {
  part *p = &x->parts[who];
  char path[LAB_PATH_BYTES];

  if (p->is_model) {
    return;
  }

  if (p->serves) {
    act(x, f, p->input);

    return;
  }

  DIR *dir = opendir(p->output);
  struct dirent *e;

  while (dir != NULL && (e = readdir(dir)) != NULL) {
    struct stat st;

    if (e->d_name[0] != '.' || strlen(e->d_name) > 2u) {
      lab_join(path, p->output, e->d_name);

      if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        act(x, f, path);
      }
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }
}

static void damage_file(experiment *x, const lab_fault *f, const char *path) {
  int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  int64_t size = lab_file_size(path);
  uint32_t hit = 0u;

  for (int64_t at = 0; fd >= 0 && at < size; at += (int64_t)x->scenario->block_bytes) {
    uint8_t byte = 0u;

    if (lab_random_chance(&x->fault_random, f->damage) && pread(fd, &byte, 1u, at) == 1) {
      byte ^= 0x40u;
      hit += pwrite(fd, &byte, 1u, at) == 1;
    }
  }

  net_close(fd);
  experiment_event(x, "storage.damaged", TRACE_NOBODY, hit, 1u);
}

static void shorten_file(experiment *x, const lab_fault *f, const char *path) {
  int64_t size = lab_file_size(path);

  if (size > 0 && truncate(path, (off_t)((double)size * (1.0 - f->damage))) == 0) {
    experiment_event(x, "storage.truncated", TRACE_NOBODY, (uint64_t)((double)size * f->damage), 1u);
  }
}

static void damage_part(experiment *x, const lab_fault *f, uint32_t who) { each_file(x, f, who, damage_file); }

static void shorten_part(experiment *x, const lab_fault *f, uint32_t who) { each_file(x, f, who, shorten_file); }

static void deny_part(experiment *x, const lab_fault *f, uint32_t who) {
  part *p = &x->parts[who];

  (void)f;

  if (!p->is_model && chmod(p->output, 0500) == 0) {
    p->denied = 1;
    experiment_event(x, "storage.denied", who, 0u, 1u);
  }
}

static void allow_part(experiment *x, const lab_fault *f, uint32_t who) {
  part *p = &x->parts[who];

  (void)f;

  if (p->denied && chmod(p->output, 0700) == 0) {
    p->denied = 0;
    experiment_event(x, "storage.allowed", who, 0u, 0u);
  }
}

static const struct { part_action act; part_action undo; } ACTIONS[FAULT_COUNT] = {
  [FAULT_STOP] = { stop_part, restart_part }, [FAULT_CRASH] = { stop_part, restart_part }, [FAULT_RESTART] = { restart_part, NULL },
  [FAULT_REMOVE] = { remove_part, NULL }, [FAULT_CORRUPT_STORAGE] = { damage_part, NULL }, [FAULT_TRUNCATE_STORAGE] = { shorten_part, NULL },
  [FAULT_DENY_STORAGE] = { deny_part, allow_part }, [FAULT_ALLOW_STORAGE] = { allow_part, NULL }, [FAULT_DRAIN] = { stop_part, restart_part }
};

static void for_each(experiment *x, const lab_fault *f, part_action act, int all) {
  int only = f->group[0] != '\0' ? scenario_group(x->scenario, f->group) : -1;
  uint32_t first = only >= 0 ? x->scenario->groups[only].first : 0u;
  uint32_t many = only >= 0 ? x->scenario->groups[only].count : x->count;
  uint32_t wanted = all ? many : f->count > 0u ? f->count : (uint32_t)(f->share * many + 0.5);
  uint32_t *list = (uint32_t *)lab_alloc(many, sizeof(uint32_t));

  for (uint32_t i = 0u; i < many; ++i) {
    list[i] = first + i;
  }

  for (uint32_t i = 0u; i < wanted && i < many; ++i) {
    uint32_t j = i + lab_random_below(&x->fault_random, many - i);
    uint32_t who = list[j];

    list[j] = list[i];
    act(x, f, who);
  }

  lab_free(list);
}

/* The conditions from one group to another now, faults included */
static lab_link conditions(const experiment *x, uint32_t from, uint32_t to) {
  lab_link link = *scenario_line(x->scenario, from, to);

  for (uint32_t i = 0u; i < x->scenario->fault_count; ++i) {
    const lab_fault *f = &x->scenario->faults[i];
    int a = scenario_group(x->scenario, f->line.from);
    int b = scenario_group(x->scenario, f->line.to);
    int all = f->line.from[0] == '\0' && f->line.to[0] == '\0';
    int fits = all || (a == (int)from && b == (int)to) || (!f->line.one_way && a == (int)to && b == (int)from);

    if (f->action == FAULT_LINK && (x->active_faults >> i & 1u) != 0u && fits) {
      link = f->line.link;
    }
  }

  return link;
}

static int is_plain(const lab_link *l) {
  return l->bandwidth == 0u && l->latency <= 100u && l->jitter == 0u && l->loss <= 0.0 && l->burst_loss <= 0.0 && l->drop_every == 0u && l->message_loss <= 0.0 &&
         l->duplicate <= 0.0 && l->corrupt <= 0.0 && l->truncate <= 0.0 && l->cut <= 0.0 && !l->down;
}

/* Lines are put in between only where the scenario gives them conditions or will cut them */
void experiment_lines(experiment *x) {
  int faults = 0;

  for (uint32_t i = 0u; i < x->scenario->fault_count; ++i) {
    faults |= x->scenario->faults[i].action == FAULT_LINK || x->scenario->faults[i].action == FAULT_PARTITION;
  }

  for (uint32_t g = 0u; g < x->scenario->group_count; ++g) {
    for (uint32_t who = 0u; who < x->count; ++who) {
      const part *p = &x->parts[who];
      lab_proxy **line = &x->proxies[g * x->count + who];
      lab_link ahead = conditions(x, g, p->group);
      lab_link back = conditions(x, p->group, g);
      uint32_t roles = x->scenario->groups[p->group].roles;
      int reached = p->serves || HAS_ROLE(roles, ROLE_RELAY);

      if (*line != NULL) {
        proxy_set(*line, &ahead, &back);
        proxy_block(*line, (uint32_t)x->apart[g][p->group] | (uint32_t)x->apart[p->group][g] << 1);
      } else if (reached && !x->scenario->native_network && (faults || !is_plain(&ahead) || !is_plain(&back))) {
        *line = proxy_new(p->port, &ahead, &back, x->scenario->seed + g * x->count + who);
      }
    }
  }
}

static void split(experiment *x, const lab_fault *f) {
  for (uint32_t a = 0u; a < x->scenario->group_count; ++a) {
    for (uint32_t b = 0u; b < x->scenario->group_count; ++b) {
      int cut = f->side[a] != LAB_NO_GROUP && f->side[b] != LAB_NO_GROUP && f->side[a] != f->side[b];

      x->apart[a][b] |= (uint8_t)(cut && (!f->one_way || f->side[a] < f->side[b]));
    }
  }
}

static void plan(experiment *x, uint64_t at, uint32_t fault, int undo) {
  for (uint32_t i = 0u; i < LAB_COUNT(x->planned); ++i) {
    if (!x->planned[i].used) {
      x->planned[i] = (planned_fault){ at, fault, undo, 1 };
      x->planned_count++;

      return;
    }
  }
}

static void carry_out(experiment *x, uint32_t index, int undo) {
  const lab_fault *f = &x->scenario->faults[index];
  part_action act = undo ? ACTIONS[f->action].undo : ACTIONS[f->action].act;

  experiment_event(x, undo ? "fault.undone" : "fault", TRACE_NOBODY, index, 1u);

  if (f->action == FAULT_LINK) {
    x->active_faults = undo ? x->active_faults & ~(1ull << index) : x->active_faults | 1ull << index;
    experiment_lines(x);
  } else if (f->action == FAULT_HEAL || (f->action == FAULT_PARTITION && undo)) {
    memset(x->apart, 0, sizeof(x->apart));
    experiment_lines(x);
  } else if (f->action == FAULT_PARTITION) {
    split(x, f);
    experiment_lines(x);
  } else if (act != NULL) {
    for_each(x, f, act, undo);
  } else if (!undo) {
    result_check(x->result, "fault carried out", CHECK_UNSUPPORTED, EVIDENCE_PROCESS, "%s has no counterpart for real programs here", FAULT_NAMES[f->action]);
  }
}

void experiment_faults(experiment *x) {
  uint64_t now = lab_now_us() - x->begun;

  if (x->planned_count == 0u && x->last_fault_at == 0u) {
    for (uint32_t i = 0u; i < x->scenario->fault_count; ++i) {
      plan(x, x->scenario->faults[i].at, i, 0);
    }
  }

  for (uint32_t i = 0u; i < LAB_COUNT(x->planned); ++i) {
    planned_fault due = x->planned[i];
    const lab_fault *f = &x->scenario->faults[due.fault];

    if (!due.used || due.at > now) {
      continue;
    }

    x->planned[i].used = 0;
    x->planned_count--;
    x->last_fault_at = lab_now_us();
    carry_out(x, due.fault, due.undo);

    if (!due.undo && f->lasts > 0u) {
      plan(x, now + f->lasts, due.fault, 1);
    }

    if (!due.undo && f->every > 0u && now + f->every <= f->until) {
      plan(x, now + f->every, due.fault, 0);
    }
  }
}
