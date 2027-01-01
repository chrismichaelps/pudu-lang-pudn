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

static void fill_part(experiment *x, const lab_fault *f, uint32_t who) {
  part *p = &x->parts[who];

  (void)f;

  if (!p->is_model && p->volume && volume_fill(p->output) == 0) {
    p->filled = 1;
    experiment_event(x, "storage.filled", who, 0u, 1u);
  }
}

static void deny_part(experiment *x, const lab_fault *f, uint32_t who) {
  part *p = &x->parts[who];

  (void)f;

  if (!p->is_model && chmod(p->output, 0500) == 0) {
    p->denied = 1;
    experiment_event(x, "storage.denied", who, 0u, 1u);
  }
}

static int still(const experiment *x, fault_kind kind, uint32_t who) { return strokes_hold(&x->strokes, x->scenario, kind, who); }

static void allow_part(experiment *x, const lab_fault *f, uint32_t who) {
  part *p = &x->parts[who];

  if (f->action == FAULT_ALLOW_STORAGE) {
    strokes_free_one(&x->strokes, x->scenario, FAULT_DENY_STORAGE, who);
    strokes_free_one(&x->strokes, x->scenario, FAULT_FILL_STORAGE, who);
  }

  if (p->denied && !still(x, FAULT_DENY_STORAGE, who) && chmod(p->output, 0700) == 0) {
    p->denied = 0;
    experiment_event(x, "storage.allowed", who, 0u, 0u);
  }

  if (p->filled && !still(x, FAULT_FILL_STORAGE, who)) {
    volume_empty(p->output);
    p->filled = 0;
    experiment_event(x, "storage.emptied", who, 0u, 0u);
  }
}

static void restart_part(experiment *x, const lab_fault *f, uint32_t who) {
  if (f->action == FAULT_RESTART) {
    strokes_free_one(&x->strokes, x->scenario, FAULT_STOP, who);
    strokes_free_one(&x->strokes, x->scenario, FAULT_CRASH, who);
    strokes_free_one(&x->strokes, x->scenario, FAULT_DRAIN, who);
  }

  if (!still(x, FAULT_STOP, who) && !still(x, FAULT_CRASH, who) && !still(x, FAULT_DRAIN, who)) {
    part_start(x, who);
  }
}

/* What each kind does to a participant when it begins and when it ends */
static const struct { part_action act; part_action release; } ACTIONS[FAULT_COUNT] = {
  [FAULT_STOP] = { stop_part, restart_part }, [FAULT_CRASH] = { stop_part, restart_part }, [FAULT_RESTART] = { restart_part, NULL },
  [FAULT_REMOVE] = { remove_part, NULL }, [FAULT_CORRUPT_STORAGE] = { damage_part, NULL }, [FAULT_TRUNCATE_STORAGE] = { shorten_part, NULL },
  [FAULT_FILL_STORAGE] = { fill_part, allow_part }, [FAULT_DENY_STORAGE] = { deny_part, allow_part }, [FAULT_ALLOW_STORAGE] = { allow_part, NULL },
  [FAULT_DRAIN] = { stop_part, restart_part }
};

static void for_each(experiment *x, const lab_fault *f, uint32_t number, part_action act) {
  int only = f->group[0] != '\0' ? scenario_group(x->scenario, f->group) : -1;
  uint32_t first = only >= 0 ? x->scenario->groups[only].first : 0u;
  uint32_t many = only >= 0 ? x->scenario->groups[only].count : x->count;
  uint32_t wanted = f->count > 0u ? f->count : (uint32_t)(f->share * many + 0.5);
  uint32_t *list = (uint32_t *)lab_alloc(many, sizeof(uint32_t));

  for (uint32_t i = 0u; i < many; ++i) {
    list[i] = first + i;
  }

  for (uint32_t i = 0u; i < wanted && i < many; ++i) {
    uint32_t j = i + lab_random_below(&x->fault_random, many - i);
    uint32_t who = list[j];

    list[j] = list[i];
    stroke_hit(&x->strokes, number, who);
    act(x, f, who);
  }

  lab_free(list);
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
      lab_link ahead = strokes_line(&x->strokes, x->scenario, g, p->group);
      lab_link back = strokes_line(&x->strokes, x->scenario, p->group, g);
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

static void plan(experiment *x, planned_fault next) {
  uint32_t i = 0u;

  while (x->planned != NULL && i < x->planned_cap && x->planned[i].used) {
    ++i;
  }

  if (x->planned == NULL || i == x->planned_cap) {
    x->planned_cap = i > 0u ? i * 2u : 16u;
    x->planned = (planned_fault *)lab_grow(x->planned, x->planned_cap, sizeof(planned_fault));
  }

  next.used = 1;
  x->planned[i] = next;
  x->planned_count++;
}

/* Applies the current partitions and conditions to the lines */
static void set_lines(experiment *x) {
  strokes_apart(&x->strokes, x->scenario, x->apart);
  experiment_lines(x);
}

/* Whether a kind has an end */
static int lasts(fault_kind kind) { return kind == FAULT_LINK || kind == FAULT_PARTITION || ACTIONS[kind].release != NULL; }

static uint32_t begin(experiment *x, uint32_t index) {
  const lab_fault *f = &x->scenario->faults[index];
  uint32_t number = stroke_begin(&x->strokes, index);

  experiment_event(x, "fault", TRACE_NOBODY, index, 1u);

  if (f->action == FAULT_HEAL) {
    strokes_end_kind(&x->strokes, x->scenario, FAULT_PARTITION);
  }

  if (f->action == FAULT_LINK || f->action == FAULT_PARTITION || f->action == FAULT_HEAL) {
    set_lines(x);
  } else if (f->action == FAULT_FILL_STORAGE) {
    uint32_t before = 0u;
    uint32_t after = 0u;

    for (uint32_t i = 0u; i < x->count; ++i) {
      before += x->parts[i].filled;
    }

    for_each(x, f, number, fill_part);

    for (uint32_t i = 0u; i < x->count; ++i) {
      after += x->parts[i].filled;
    }

    if (after == before) {
      result_check(x->result, "fault carried out", CHECK_UNSUPPORTED, EVIDENCE_PROCESS, "%s has no counterpart for real programs here", FAULT_NAMES[f->action]);
    }
  } else if (ACTIONS[f->action].act != NULL) {
    for_each(x, f, number, ACTIONS[f->action].act);
  } else {
    result_check(x->result, "fault carried out", CHECK_UNSUPPORTED, EVIDENCE_PROCESS, "%s has no counterpart for real programs here", FAULT_NAMES[f->action]);
  }

  if (!lasts(f->action)) {
    stroke_end(&x->strokes, number);
  }

  return number;
}

static void end(experiment *x, uint32_t index, uint32_t number) {
  const lab_fault *f = &x->scenario->faults[index];
  stroke ended = x->strokes.all[number];

  experiment_event(x, "fault.undone", TRACE_NOBODY, index, 1u);
  x->strokes.all[number] = (stroke){ .lives = 0u };

  if (f->action == FAULT_LINK || f->action == FAULT_PARTITION) {
    set_lines(x);
  }

  for (uint32_t i = 0u; ACTIONS[f->action].release != NULL && i < ended.count; ++i) {
    ACTIONS[f->action].release(x, f, ended.victims[i]);
  }

  lab_free(ended.victims);
}

void experiment_faults(experiment *x) {
  uint64_t now = lab_now_us() - x->begun;

  if (x->planned == NULL) {
    for (uint32_t i = 0u; i < x->scenario->fault_count; ++i) {
      plan(x, (planned_fault){ .at = x->scenario->faults[i].at, .fault = i });
    }
  }

  for (uint32_t i = 0u; x->planned != NULL && i < x->planned_cap; ++i) {
    planned_fault due = x->planned[i];

    if (!due.used || due.at > now) {
      continue;
    }

    const lab_fault *f = &x->scenario->faults[due.fault];

    x->planned[i].used = 0;
    x->planned_count--;
    x->last_fault_at = lab_now_us();

    if (due.undo) {
      end(x, due.fault, due.number);
      continue;
    }

    uint32_t number = begin(x, due.fault);

    if (f->lasts > 0u && lasts(f->action)) {
      plan(x, (planned_fault){ .at = now + f->lasts, .fault = due.fault, .number = number, .undo = 1 });
    }

    if (f->every > 0u && now + f->every <= f->until) {
      plan(x, (planned_fault){ .at = now + f->every, .fault = due.fault });
    }
  }
}
