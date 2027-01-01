/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * A circle in the model. Joins and lists cross a line with the delay and the
 * loss of the scenario. A lost message is sent again. No socket is opened.
 */
#include <string.h>

#include "world.h"

#define CIRCLE_MOST 32u
#define CIRCLE_DEVICES 64u
#define CIRCLE_RETRY LAB_SECOND
#define CIRCLE_EVENTS 4096u

typedef enum { CIRCLE_JOIN, CIRCLE_LIST, CIRCLE_REFUSE, CIRCLE_AGAIN } circle_kind;

typedef struct {
  uint64_t at;
  uint32_t from;
  uint32_t to;
  uint32_t seen;
  circle_kind kind;
  circle_kind again;
  int wrong;
} circle_event;

typedef struct {
  const lab_scenario *scenario;
  lab_random random;
  uint64_t now;
  uint32_t keeper;
  uint32_t count;
  uint32_t members;
  uint32_t refused;
  uint32_t learned;
  uint8_t honest[CIRCLE_DEVICES];
  uint8_t joined[CIRCLE_DEVICES];
  uint8_t knows[CIRCLE_DEVICES];
  uint8_t refused_once[CIRCLE_DEVICES];
  circle_event events[CIRCLE_EVENTS];
  uint32_t event_count;
} circle;

static void later(circle *c, uint64_t at, uint32_t from, uint32_t to, circle_kind kind, circle_kind again, uint32_t seen, int wrong) {
  if (c->event_count < CIRCLE_EVENTS) {
    c->events[c->event_count++] = (circle_event){ at, from, to, seen, kind, again, wrong };
  }
}

static void send(circle *c, uint32_t from, uint32_t to, circle_kind kind, uint32_t seen, int wrong) {
  const lab_link *line = scenario_line(c->scenario, scenario_group_of(c->scenario, from), scenario_group_of(c->scenario, to));
  double loss = line->message_loss > 0.0 ? line->message_loss : line->loss;

  if (lab_random_chance(&c->random, loss)) {
    later(c, c->now + CIRCLE_RETRY, from, to, CIRCLE_AGAIN, kind, seen, wrong);

    return;
  }

  later(c, c->now + line->latency, from, to, kind, kind, seen, wrong);
}

static void tell_list(circle *c) {
  for (uint32_t i = 0u; i < c->count; ++i) {
    if (c->joined[i]) {
      send(c, c->keeper, i, CIRCLE_LIST, c->members, 0);
    }
  }
}

static void hear(circle *c, const circle_event *e) {
  if (e->kind == CIRCLE_AGAIN) {
    send(c, e->from, e->to, e->again, e->seen, e->wrong);

    return;
  }

  if (e->kind == CIRCLE_JOIN && e->to == c->keeper) {
    if (e->wrong || c->members + 1u >= CIRCLE_MOST) {
      if (!c->refused_once[e->from]) {
        c->refused_once[e->from] = 1u;
        c->refused++;
      }

      send(c, c->keeper, e->from, CIRCLE_REFUSE, 0u, e->wrong);

      return;
    }

    if (!c->joined[e->from]) {
      c->joined[e->from] = 1u;
      c->members++;
      tell_list(c);
    }

    return;
  }

  if (e->kind == CIRCLE_LIST && c->joined[e->to] && e->seen == c->members && !c->knows[e->to]) {
    c->knows[e->to] = 1u;
    c->learned++;
  }

  if (e->kind == CIRCLE_REFUSE) {
    c->knows[e->to] = 1u;
  }
}

static int next_event(circle *c, circle_event *out) {
  uint32_t best = c->event_count;

  for (uint32_t i = 0u; i < c->event_count; ++i) {
    if (best == c->event_count || c->events[i].at < c->events[best].at) {
      best = i;
    }
  }

  if (best == c->event_count) {
    return 0;
  }

  *out = c->events[best];
  c->events[best] = c->events[--c->event_count];

  return 1;
}

static int settled(const circle *c) {
  for (uint32_t i = 0u; i < c->count; ++i) {
    if (i != c->keeper && !c->knows[i]) {
      return 0;
    }
  }

  return c->keeper != NOBODY;
}

void circle_run(const lab_scenario *s, lab_result *r) {
  circle c;
  circle_event e;

  memset(&c, 0, sizeof(c));
  c.scenario = s;
  c.random = lab_random_from(s->seed, "circle");
  c.count = s->node_count;
  c.keeper = NOBODY;

  if (s->node_count > CIRCLE_DEVICES) {
    result_check(r, "prepared", CHECK_FAILED, EVIDENCE_SIMULATED, "a circle in the model holds at most %u devices", CIRCLE_DEVICES);

    return;
  }

  for (uint32_t i = 0u; i < s->node_count; ++i) {
    if (HAS_ROLE(s->groups[scenario_group_of(s, i)].roles, ROLE_KEEPER)) {
      c.keeper = i;
    }
  }

  for (uint32_t i = 0u; i < s->node_count; ++i) {
    const lab_group *g = &s->groups[scenario_group_of(s, i)];

    if (i != c.keeper) {
      c.honest[i] = g->behaviour != BEHAVIOUR_INTRUDER;
      send(&c, i, c.keeper, CIRCLE_JOIN, 0u, !c.honest[i]);
    }
  }

  while (!settled(&c) && next_event(&c, &e)) {
    if (e.at > s->timeout) {
      break;
    }

    c.now = e.at;
    hear(&c, &e);
  }

  result_metric(r, "sim_circle_members", c.learned, "members", EVIDENCE_SIMULATED);
  result_metric(r, "sim_circle_refused", c.refused, "members", EVIDENCE_SIMULATED);
  result_check(r, "finished", settled(&c) ? CHECK_PASSED : CHECK_INCONCLUSIVE, EVIDENCE_SIMULATED, "%u members learned the list and %u joins were refused",
               c.learned, c.refused);
  result_expect(r, s, EVIDENCE_SIMULATED);
  result_note(r, "This is a model of a circle. No socket was opened and no PUDN program ran, so it says nothing about their code.");
}
