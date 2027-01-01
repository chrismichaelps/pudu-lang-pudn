/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What an experiment with real programs keeps while it runs.
 */
#ifndef LAB_EXPERIMENT_H
#define LAB_EXPERIMENT_H

#include "real.h"

typedef enum { PART_WAITING, PART_STARTING, PART_WORKING, PART_DONE, PART_DOWN, PART_GONE } part_state;

typedef struct {
  uint32_t group;
  part_state state;
  int serves;                    /* Offers the object */
  int fetches;                   /* Is expected to get it */
  int is_model;                  /* Of the laboratory */
  int denied;
  int volume;                    /* The output is on a volume of its own */
  int filled;                    /* Filler is on that volume */
  int ready;                     /* Its daemon has said so */
  uint16_t port;
  uint16_t inside;               /* Where a translated program listens; 0 when it is not translated */
  uint32_t failures;
  uint32_t restarts;
  uint32_t crashes;
  uint32_t over_limit;
  int wrong;                     /* Finished with something else than the object */
  uint64_t retry_at;
  uint64_t started_at;
  uint64_t done_at;
  double processor;
  uint64_t most_memory;
  uint32_t most_files;
  char folder[LAB_PATH_BYTES];
  char output[LAB_PATH_BYTES];
  char input[LAB_PATH_BYTES];
  char log[LAB_PATH_BYTES];
  char said[160];                /* What it said when it failed */
  char *link;
  char *shared;                  /* The line in which it told its link */
  const lab_adapter *adapter;
  lab_process *daemon;
  lab_process *job;
  lab_peer *peer;
  lab_caller *caller;
  lab_meeting *meeting;
  lab_gate *gate;
} part;

typedef struct {
  uint64_t at;
  uint32_t fault;
  uint32_t number;               /* Of the stroke, for an end */
  int undo;
  int used;
} planned_fault;

typedef struct {
  const lab_scenario *scenario;
  const real_options *options;
  lab_result *result;
  lab_trace *trace;
  uint64_t opened;               /* Events count from here, everything else from the next */
  uint64_t begun;
  uint32_t count;
  part *parts;
  lab_adapter *adapters[LAB_GROUPS];
  lab_proxy **proxies;           /* From each group to each participant */
  wire_object object;
  char descriptor[LAB_PATH_BYTES];
  char object_file[LAB_PATH_BYTES];
  wire_link link;                /* Of the object, without addresses */
  process_limits limits;
  planned_fault *planned;
  uint32_t planned_cap;
  uint32_t planned_count;
  uint8_t apart[LAB_GROUPS][LAB_GROUPS];
  strokes strokes;               /* Faults in effect */
  uint32_t escaped;              /* Escaped programs counted before this experiment */
  uint64_t last_fault_at;
  lab_random fault_random;
  peer_counts peers;
  peer_counts callers;
  meeting_counts meetings;
  line_counts lines;
  int kept_to_ports;             /* Programs were kept to the ports they were given */
} experiment;

void part_start(experiment *x, uint32_t who);
void part_stop(experiment *x, uint32_t who, int crash);
uint16_t part_listen(const part *p);
void part_look(experiment *x, uint32_t who);
void experiment_event(experiment *x, const char *kind, uint32_t who, uint64_t value, uint8_t severity);
void experiment_lines(experiment *x);
/* Carries out what is due */
void experiment_faults(experiment *x);
void experiment_judge(experiment *x, int cancelled);

#endif
