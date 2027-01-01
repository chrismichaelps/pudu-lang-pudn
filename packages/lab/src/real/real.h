/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Experiments with real programs. The laboratory knows a program only through
 * its adapter, a document that says how to start it; it links none of its code.
 */
#ifndef LAB_REAL_H
#define LAB_REAL_H

#include "platform.h"
#include "report.h"
#include "scenario.h"
#include "wire.h"
#include "world.h"

/* Adapters */

typedef enum { COMMAND_DAEMON, COMMAND_SHARE, COMMAND_FETCH, COMMAND_RELAY, COMMAND_DIRECTORY, COMMAND_BOX, COMMAND_CIRCLE, COMMAND_PUBLISH, COMMAND_WITHDRAW, COMMAND_END, COMMAND_STOP, COMMAND_COUNT } command_kind;
extern const char *const COMMAND_NAMES[];

typedef struct {
  char name[LAB_NAME_BYTES];
  char program[LAB_PATH_BYTES];
  char folder[LAB_PATH_BYTES];   /* Where the adapter is */
  json *document;
} lab_adapter;

/* What the words in braces of an adapter stand for. Empty ones leave their option out. */
typedef struct {
  const char *folder;
  const char *output;
  const char *input;
  const char *name;
  const char *descriptor;
  const char *link;
  const char *relay;
  const char *directory;
  uint16_t port;
  uint64_t block;
  uint64_t upload;
  uint64_t download;
  int outside;                   /* May leave this computer */
  const uint16_t *ports;         /* When set, the only ports the program may connect to */
  uint32_t port_count;
} adapter_values;

typedef struct {
  const char *adapters;          /* Folder of the adapters */
  const char *folder;            /* Folder of the run, or NULL for none */
  const char *overrides[16];     /* name=path runs another build of a program */
  uint32_t override_count;
  uint64_t trace_lines;
  int allow_network;             /* May speak to other computers */
} real_options;

lab_adapter *adapter_load(const real_options *options, const char *name, char why[256]);
void adapter_free(lab_adapter *adapter);
int adapter_can(const lab_adapter *adapter, command_kind kind);
const char *adapter_ready(const lab_adapter *adapter, command_kind kind);
int adapter_stays(const lab_adapter *adapter, command_kind kind);
/* Why an attack cannot reach this program, or NULL */
const char *adapter_beyond(const lab_adapter *adapter, const char *attack);
/* The digest of a file the adapter names for the program to run, or none */
void adapter_script(const lab_adapter *adapter, char out[65]);
/* Starts one command; the caller frees the process */
lab_process *adapter_start(const lab_adapter *adapter, command_kind kind, const adapter_values *values, const process_limits *limits, int isolated, const char *log, char why[256]);

/* A line between programs: whoever connects to its port reaches the other one under its conditions */
typedef struct lab_proxy lab_proxy;
lab_proxy *proxy_new(uint16_t to, const lab_link *ahead, const lab_link *back, uint64_t seed);
uint16_t proxy_port(const lab_proxy *proxy);
void proxy_set(lab_proxy *proxy, const lab_link *ahead, const lab_link *back);
/* Which ways carry nothing: 1 towards the program, 2 back */
void proxy_block(lab_proxy *proxy, uint32_t ways);
void proxy_counts(lab_proxy *proxy, line_counts *add);
void proxy_free(lab_proxy *proxy);

/* The outside of an address translation: every connection that arrives is closed */
typedef struct lab_gate lab_gate;
lab_gate *gate_new(uint16_t port);
void gate_free(lab_gate *gate);

/* Participants of the laboratory that speak the protocol over real sockets */
typedef struct {
  uint64_t greetings, refused, requests, blocks, spoiled, foreign, foreign_served, wrong_blocks, sessions_now, sessions_most;
} peer_counts;

typedef struct lab_peer lab_peer;
typedef struct {
  const wire_object *object;
  behaviour_kind behaviour;
  double misbehaves;
  uint64_t upload;
  uint64_t seed;
  uint32_t defects;
} peer_plan;
lab_peer *peer_serve(const peer_plan *plan, uint16_t port);
uint16_t peer_port(const lab_peer *peer);
peer_counts peer_stop(lab_peer *peer);

/* Somebody who downloads, or attacks, until it is done or told to stop */
typedef struct lab_caller lab_caller;
lab_caller *caller_start(const peer_plan *plan, const uint16_t *ports, uint32_t count);
/* 0 while it works, 1 when it has the whole object, 2 when it has a wrong one */
int caller_state(lab_caller *caller);
peer_counts caller_stop(lab_caller *caller);

/* A relay and a directory of the laboratory's own */
typedef struct {
  uint64_t joins, paired, refused, bytes, invalid, sessions_most, records;
} meeting_counts;
typedef struct lab_meeting lab_meeting;
lab_meeting *relay_start(const lab_relay_limits *limits, behaviour_kind conduct, uint16_t port, uint64_t seed);
lab_meeting *directory_start(behaviour_kind conduct, uint16_t port, uint64_t seed);
uint16_t meeting_port(const lab_meeting *meeting);
meeting_counts meeting_stop(lab_meeting *meeting);

/* Runs a scenario of the process, mixed or network mode and fills the result */
void real_run(const lab_scenario *scenario, const real_options *options, lab_result *result);

#endif
