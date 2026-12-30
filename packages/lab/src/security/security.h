/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Security work: known attacks against live programs of this computer, and a
 * search for inputs that break a parser.
 */
#ifndef LAB_SECURITY_H
#define LAB_SECURITY_H

#include "real.h"

/* Attacks */

typedef enum { VICTIM_PEER, VICTIM_RELAY, VICTIM_DIRECTORY, VICTIM_GATEWAY, VICTIM_FETCHER, VICTIM_BOX, VICTIM_CIRCLE, VICTIM_CHANNEL, VICTIM_COUNT } victim_kind;
extern const char *const VICTIM_NAMES[];

typedef struct {
  uint16_t port;
  uint16_t gateway;
  const char *home;              /* Folder of the program */
  const wire_link *link;
  const wire_object *object;
  char invite[2048];             /* Leads to the box, circle or channel, else empty */
  char place[65];
  lab_process *process;
  lab_random random;
  int (*order)(void *who, command_kind kind); /* Lets the owner of the program run another command. 0 when it worked. */
  void *who;
  uint32_t called;               /* Lines on which it greeted a hostile server */
  uint32_t sent;                 /* Attempts */
  uint32_t given;                /* Those that got what they must not get */
  char detail[200];
} victim;

typedef struct {
  const char *name;
  const char *about;
  victim_kind against;
  void (*run)(victim *v);
  /* Instead of run: how a hostile server treats somebody who downloads from it */
  void (*serve)(victim *v, wire_session *session, int kind, const lab_text *asked);
} lab_attack;

/* The lists grow by adding to them; whoever runs attacks knows none by name */
extern const lab_attack ATTACK_LIST[];
extern const uint32_t ATTACK_COUNT;
extern const lab_attack SENDING_ATTACKS[];
extern const uint32_t SENDING_ATTACK_COUNT;
extern const lab_attack CHANNEL_ATTACKS[];
extern const uint32_t CHANNEL_ATTACK_COUNT;
/* Each attack of every list in turn, NULL after the last */
const lab_attack *attack_at(uint32_t index);

/* Whether somebody honest can still give to the box, or join the circle */
int sending_serves(uint16_t port, const char *place, victim_kind kind, const wire_object *object, uint64_t deadline);

/* Whether the channel still tells what is current */
int channel_serves(uint16_t port, const char *place, uint64_t deadline);

/* Runs all of them, or only one, against the programs of an adapter */
void attacks_run(const real_options *options, const char *adapter, const char *only, uint64_t seed, lab_result *result);

/* Fuzzing */

typedef struct {
  const char *program;           /* Built from packages/lab/fuzz */
  const char *target;
  const char *corpus;            /* Folder; interesting inputs are added when grows is set */
  const char *folder;            /* Folder of the run; what breaks the target goes to findings */
  uint64_t seed;
  uint64_t runs;
  uint64_t time;                 /* Microseconds, 0 for no limit */
  uint32_t largest;              /* Bytes of an input */
  int grows;
} fuzz_plan;

typedef struct {
  uint64_t runs;
  uint32_t corpus;
  uint32_t interesting;
  uint32_t edges;
  uint32_t findings;             /* Different ones */
  uint32_t repeats;              /* Ways to one already known */
} fuzz_counts;

/* NULL when walls stand around the fuzz programs, or why there are none */
const char *fuzz_open_to_all(void);
/* Names of the targets a program holds, one per line. NULL when it cannot tell. */
char *fuzz_targets(const char *program, const char *folder);
int fuzz_run(const fuzz_plan *plan, lab_result *result, fuzz_counts *counts);
/* One input again. Returns 1 when it breaks the target, 0 when it does not, -1 when it could not run. */
int fuzz_replay(const char *program, const char *target, const char *input, const char *folder, char signature[65], char said[200]);

#endif
