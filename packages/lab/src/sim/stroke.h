/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The faults in effect at a moment. A stroke is one occurrence of a fault of the
 * scenario, with the participants it applies to.
 */
#ifndef LAB_STROKE_H
#define LAB_STROKE_H

#include "scenario.h"

typedef struct {
  uint32_t fault;                /* Its place in the scenario */
  uint8_t lives;                 /* 0 free, 1 in effect, 2 lifted before its planned end */
  uint32_t *victims;
  uint32_t count;
  uint32_t cap;
} stroke;

typedef struct {
  stroke *all;
  uint32_t count;
  uint32_t cap;
} strokes;

/* Returns the number of the new stroke */
uint32_t stroke_begin(strokes *s, uint32_t fault);
void stroke_hit(strokes *s, uint32_t number, uint32_t who);
void stroke_end(strokes *s, uint32_t number);
/* Lifts all strokes of a kind */
void strokes_end_kind(strokes *s, const lab_scenario *scenario, fault_kind kind);
/* Removes a participant from all strokes of a kind */
void strokes_free_one(strokes *s, const lab_scenario *scenario, fault_kind kind, uint32_t who);
int strokes_live(const strokes *s, uint32_t fault);
/* Whether a stroke of a kind applies to a participant */
int strokes_hold(const strokes *s, const lab_scenario *scenario, fault_kind kind, uint32_t who);
/* Fills in which groups do not reach which */
void strokes_apart(const strokes *s, const lab_scenario *scenario, uint8_t apart[LAB_GROUPS][LAB_GROUPS]);
/* The conditions of a line at this moment */
lab_link strokes_line(const strokes *s, const lab_scenario *scenario, uint32_t from, uint32_t to);
void strokes_clear(strokes *s);

#endif
