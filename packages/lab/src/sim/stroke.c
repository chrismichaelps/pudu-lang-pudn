/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The set of strokes and the queries over it.
 */
#include "stroke.h"

#include <string.h>

uint32_t stroke_begin(strokes *s, uint32_t fault) {
  uint32_t number = 0u;

  while (number < s->count && s->all[number].lives) {
    ++number;
  }

  if (number == s->cap) {
    s->cap = s->cap > 0u ? s->cap * 2u : 8u;
    s->all = (stroke *)lab_grow(s->all, s->cap, sizeof(stroke));
  }

  s->count = number == s->count ? s->count + 1u : s->count;
  s->all[number] = (stroke){ .fault = fault, .lives = 1u };

  return number;
}

void stroke_hit(strokes *s, uint32_t number, uint32_t who) {
  stroke *one = &s->all[number];

  if (one->count == one->cap) {
    one->cap = one->cap > 0u ? one->cap * 2u : 4u;
    one->victims = (uint32_t *)lab_grow(one->victims, one->cap, sizeof(uint32_t));
  }

  one->victims[one->count++] = who;
}

void stroke_end(strokes *s, uint32_t number) {
  lab_free(s->all[number].victims);
  s->all[number] = (stroke){ .lives = 0u };
}

void strokes_end_kind(strokes *s, const lab_scenario *scenario, fault_kind kind) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    if (s->all[i].lives && scenario->faults[s->all[i].fault].action == kind) {
      s->all[i].count = 0u;
      s->all[i].lives = 2u;
    }
  }
}

void strokes_free_one(strokes *s, const lab_scenario *scenario, fault_kind kind, uint32_t who) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    stroke *one = &s->all[i];

    for (uint32_t j = 0u; one->lives && scenario->faults[one->fault].action == kind && j < one->count; ++j) {
      if (one->victims[j] == who) {
        one->victims[j--] = one->victims[--one->count];
      }
    }
  }
}

int strokes_live(const strokes *s, uint32_t fault) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    if (s->all[i].lives == 1u && s->all[i].fault == fault) {
      return 1;
    }
  }

  return 0;
}

int strokes_hold(const strokes *s, const lab_scenario *scenario, fault_kind kind, uint32_t who) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    const stroke *one = &s->all[i];

    for (uint32_t j = 0u; one->lives && scenario->faults[one->fault].action == kind && j < one->count; ++j) {
      if (one->victims[j] == who) {
        return 1;
      }
    }
  }

  return 0;
}

void strokes_apart(const strokes *s, const lab_scenario *scenario, uint8_t apart[LAB_GROUPS][LAB_GROUPS]) {
  memset(apart, 0, LAB_GROUPS * LAB_GROUPS);

  for (uint32_t i = 0u; i < scenario->fault_count; ++i) {
    const lab_fault *f = &scenario->faults[i];
    int lasts = f->action == FAULT_PARTITION && strokes_live(s, i);

    for (uint32_t a = 0u; lasts && a < scenario->group_count; ++a) {
      for (uint32_t b = 0u; b < scenario->group_count; ++b) {
        int split = f->side[a] != LAB_NO_GROUP && f->side[b] != LAB_NO_GROUP && f->side[a] != f->side[b];

        apart[a][b] |= (uint8_t)(split && (!f->one_way || f->side[a] < f->side[b]));
      }
    }
  }
}

/* An end without a name stands for every group */
static int names(const lab_scenario *scenario, const lab_line *line, uint32_t from, uint32_t to) {
  return (line->from[0] == '\0' || scenario_group(scenario, line->from) == (int)from) && (line->to[0] == '\0' || scenario_group(scenario, line->to) == (int)to);
}

lab_link strokes_line(const strokes *s, const lab_scenario *scenario, uint32_t from, uint32_t to) {
  lab_link link = *scenario_line(scenario, from, to);

  for (uint32_t i = 0u; i < scenario->fault_count; ++i) {
    const lab_fault *f = &scenario->faults[i];

    if (f->action != FAULT_LINK || !strokes_live(s, i)) {
      continue;
    }

    if (names(scenario, &f->line, from, to) || (!f->line.one_way && names(scenario, &f->line, to, from))) {
      link = f->line.link;
    }
  }

  return link;
}

void strokes_clear(strokes *s) {
  for (uint32_t i = 0u; i < s->count; ++i) {
    lab_free(s->all[i].victims);
  }

  lab_free(s->all);
  *s = (strokes){ NULL, 0u, 0u };
}
