/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The simulated world. Time is a number that jumps from one event to the next,
 * so nothing waits, and equal seeds give equal histories. Its participants
 * follow the published protocol at the level of messages; what they carry is
 * marked true or forged in place of real bytes, which leaves the laboratory a
 * judge that does not depend on what a participant believes.
 */
#ifndef LAB_WORLD_H
#define LAB_WORLD_H

#include "report.h"
#include "scenario.h"
#include "stroke.h"

#define NOBODY 0xffffffffu
#define FRAME_BYTES 26u          /* Length, header and tag of a sealed frame */
#define HELLO_BYTES 72u
#define FIND_BYTES 800u
#define RECORDS_PER_KEY 64u
#define RECORDS_PER_KEY_AND_HOST 8u
#define RECORDS_IN_REPLY 16u

/* Lines */

typedef struct {
  uint64_t free_at;              /* When the next byte may leave */
  uint64_t last_at;              /* When the latest one arrives */
  uint32_t packets;
  uint8_t bursting;
  uint8_t used;                  /* Whether a packet has passed */
} line_state;

typedef struct {
  uint64_t arrives;
  uint8_t lost;                  /* Never arrives */
  uint8_t broken;                /* The connection ends */
  uint8_t damaged;
  uint8_t twice;
  uint8_t late;                  /* Overtaken by what was sent after it */
} transit;

typedef struct {
  uint64_t bytes_sent, bytes_received, packets_dropped, packets_resent, messages_lost, messages_reordered, messages_twice, messages_damaged;
  uint64_t delay_total, messages, arrived, queue_most; /* The delay is the sum over those that arrived */
  uint64_t measured_delay_total, measured_arrived;     /* Real lines: the time from the read to the write */
} line_counts;

/* Reliable lines send lost packets again; a datagram that is lost stays lost */
transit line_send(const lab_link *link, line_state *state, uint64_t now, uint64_t bytes, uint64_t *sender_free, uint64_t sender_rate, int reliable,
                  lab_random *random, line_counts *counts);

/* Events */

typedef enum {
  EVENT_START, EVENT_CONNECT, EVENT_MESSAGE, EVENT_HOP, EVENT_WATCH, EVENT_ASK_AGAIN, EVENT_WRITTEN, EVENT_PERSIST, EVENT_FAULT, EVENT_UNDO,
  EVENT_UPDATE, EVENT_REWIRE, EVENT_LOOK, EVENT_ATTACK, EVENT_LIFETIME
} event_kind;

typedef enum {
  MESSAGE_OPEN, MESSAGE_ACCEPT, MESSAGE_REFUSE, MESSAGE_HELLO, MESSAGE_WELCOME, MESSAGE_MAP, MESSAGE_MAP_ANSWER, MESSAGE_GET, MESSAGE_BLOCK,
  MESSAGE_FOREIGN, MESSAGE_FOREIGN_ANSWER, MESSAGE_UPDATE, MESSAGE_CLOSE, MESSAGE_FIND, MESSAGE_REPLY, MESSAGE_ANNOUNCE
} message_kind;

#define FLAG_FORGED 1u
#define FLAG_EMPTY 2u
#define FLAG_MALFORMED 4u
#define FLAG_DAMAGED 8u
#define FLAG_NO_PROOF 16u
#define FLAG_BACK 32u            /* From the one who was called to the one who called */
#define FLAG_LEAKED 64u          /* Holds what the asker had no right to */
#define FLAG_READ 128u           /* Has gone through the line of the receiver */
#define FLAG_OTHER 256u          /* Content of another block */
#define FLAG_SHORT 512u          /* Block cut short */
#define FLAG_REPLAY 1024u        /* Send the previous block answer again */

typedef struct {
  uint64_t at;
  uint64_t order;                /* Orders events of the same moment */
  uint8_t kind;
  uint8_t message;
  uint16_t flags;
  uint32_t a;
  uint32_t b;
  uint32_t turn;                 /* Life of the participant or connection it is meant for */
  uint32_t block;
  uint32_t bytes;
  uint32_t count;
} sim_event;

typedef struct {
  sim_event *events;
  size_t count;
  size_t cap;
  uint64_t next_order;
} event_queue;

void queue_push(event_queue *queue, sim_event event);
int queue_pop(event_queue *queue, sim_event *event);

/* Participants */

typedef enum { NODE_CREATED, NODE_LIVE, NODE_STOPPED, NODE_REMOVED } node_state;

typedef struct {
  uint32_t who;
  uint32_t strikes;
  uint64_t retry_at;
  uint8_t banned;
  uint8_t connected;
} acquaintance;

typedef struct {
  uint32_t who;
  uint32_t host;
} directory_record;

typedef struct {
  uint32_t group;
  uint32_t turn;                 /* Grows with every start and stop */
  uint32_t region;
  uint8_t state;
  uint8_t disk_full;
  uint8_t denied;
  uint8_t certificate_expired;
  uint8_t draining;
  uint8_t wants;                 /* Its completion is waited for */
  uint32_t have_count;
  uint32_t wrong_count;
  uint32_t outgoing;
  uint32_t inbound;
  uint32_t sessions;             /* Through this relay */
  uint32_t pending;
  uint64_t *have;                /* Each points into one table of bits */
  uint64_t *asked;
  uint64_t *wrong;               /* Known to the laboratory only */
  uint64_t *safe;                /* On the disk for good */
  uint64_t *updates;
  acquaintance *known;
  uint32_t known_count;
  uint32_t known_cap;
  directory_record *records;
  uint32_t record_count;
  uint32_t *held;                /* Connections it takes part in, as either side or as the relay */
  uint32_t held_count;
  uint32_t held_cap;
  uint32_t relay_turn;
  uint64_t up_free;
  uint64_t down_free;
  uint64_t relay_free;
  uint64_t retry_at;
  uint64_t started_at;
  uint64_t first_at;
  uint64_t done_at;
} sim_node;

typedef enum { LINE_FREE, LINE_OPENING, LINE_GREETING, LINE_OPEN } connection_state;

typedef struct {
  uint8_t state;
  uint8_t admitted;              /* Counted at the relay */
  uint8_t counted;               /* Counted at the one called */
  uint8_t authorized;
  uint8_t mapped;
  uint8_t idle_rounds;
  uint32_t a;
  uint32_t b;
  uint32_t relay;
  uint32_t known_at;             /* Place of b among those a knows */
  uint32_t turn;
  uint32_t in_flight;
  uint32_t window;
  uint32_t sent[2];              /* Messages each way, as both sides count them */
  uint32_t heard[2];
  uint32_t last_block[2];        /* Count of the last block answer each way */
  uint8_t answered[2];           /* A block answer has already gone each way */
  uint64_t progress_at;
  uint64_t *map;
  uint64_t *mine;                /* Blocks asked here */
  line_state lines[4];
} connection;

typedef struct {
  uint64_t verified, forged_refused, forged_accepted, wrong_trusted, invalid_messages, authentication_failures, foreign_refused, foreign_served;
  uint64_t connects, disconnects, refusals, failures, restarts, timeouts, invalid_transitions, limit_violations, empty_answers;
  uint64_t block_bytes, origin_bytes, peer_bytes, relay_bytes, relay_refused, relay_most_sessions, relay_most_queue;
  uint64_t read_failures, write_failures, torn, lost_on_crash, evicted, repeats_ignored, repeats_applied, blocks_repeated, lookups, records_refused, false_records;
  uint64_t completions, false_completions, inbound_most, processed;
} sim_counts;

typedef struct {
  const lab_scenario *scenario;
  lab_trace *trace;
  uint64_t now;
  event_queue queue;
  uint32_t node_count;
  uint32_t blocks;
  uint32_t words;                /* 64 blocks in each */
  uint32_t update_words;
  sim_node *nodes;
  uint64_t *bits;
  connection *connections;
  uint32_t connection_count;
  uint32_t connection_cap;
  uint32_t *free_connections;
  uint32_t free_count;
  uint64_t *connection_bits;     /* Two rows for each connection */
  uint32_t *relays;
  uint32_t relay_count;
  uint32_t *directories;
  uint32_t directory_count;
  uint32_t waiting;              /* Participants that still want something */
  uint32_t faults_left;
  uint32_t updates_told;
  uint64_t last_fault_at;
  strokes strokes;               /* Faults in effect */
  uint8_t apart[LAB_GROUPS][LAB_GROUPS];
  lab_link lines[LAB_GROUPS][LAB_GROUPS];
  line_state *mail;              /* Lines of datagrams: to and from each directory, for each participant */
  lab_random line_random;
  lab_random choice_random;
  lab_random fault_random;
  lab_random disk_random;
  lab_random behaviour_random;
  line_counts line_counts;
  sim_counts counts;
} world;

world *world_new(const lab_scenario *scenario, lab_trace *trace);
void world_free(world *w);
/* Returns 0 at the end of the history, 1 when time ran out, 2 when it had too many events, 3 when somebody stopped it, 4 when too many waited at once */
int world_run(world *w);

static inline const lab_group *group_of(const world *w, uint32_t node) { return &w->scenario->groups[w->nodes[node].group]; }

static inline int bit_get(const uint64_t *bits, uint32_t i) { return (int)(bits[i / 64u] >> (i % 64u) & 1u); }

static inline void bit_set(uint64_t *bits, uint32_t i) { bits[i / 64u] |= 1ull << (i % 64u); }

static inline void bit_clear(uint64_t *bits, uint32_t i) { bits[i / 64u] &= ~(1ull << (i % 64u)); }

void world_note(world *w, const char *kind, uint32_t who, uint32_t other, uint64_t value, uint8_t severity);
void world_later(world *w, uint64_t after, event_kind kind, uint32_t a, uint32_t block);
void world_know(world *w, uint32_t who, uint32_t other);
void world_start_node(world *w, uint32_t who);
/* The moment at which a participant starts by the scenario */
uint64_t world_start_time(const world *w, uint32_t who);
void world_stop_node(world *w, uint32_t who, int crash, int remove);
void world_connect(world *w, uint32_t who);
void world_drop_block(world *w, uint32_t who, uint32_t block);
int world_converged(const world *w);
/* Resolves which conditions hold between any two groups now */
void world_set_lines(world *w);

/* Strategies, each made from its kind */

typedef struct {
  uint16_t flags;                /* How the answer is spoiled */
  uint8_t silent;                /* No answer at all */
  uint8_t closes;
  uint64_t delay;
} answer_plan;

typedef struct {
  const char *about;
  uint8_t hostile;               /* Not somebody whose success is waited for */
  uint8_t claims_all;            /* Offers blocks it does not have */
  uint8_t claims_none;
  uint8_t attacks;               /* Acts by itself from time to time */
  void (*answer)(world *w, uint32_t who, uint32_t block, answer_plan *plan);
} behaviour;
const behaviour *behaviour_make(behaviour_kind kind);
void behaviour_attack(world *w, uint32_t who);

typedef void (*topology_builder)(world *w);
topology_builder topology_make(topology_kind kind);

typedef void (*fault_action)(world *w, const lab_fault *fault, uint32_t number);
/* Carries out a fault of the scenario and returns the number of its stroke */
uint32_t fault_begin(world *w, uint32_t index);
/* Whether a kind has an end */
int fault_lasts(fault_kind kind);
/* Whether a fault keeps a participant stopped */
int fault_stops(const world *w, uint32_t who);
void fault_end(world *w, uint32_t index, uint32_t number);

/* What a simulation shows of a rule the protocol states */
typedef struct {
  check_status status;
  char detail[300];
} finding;
typedef void (*invariant_check)(const world *w, int ending, finding *out);
invariant_check invariant_make(invariant_kind kind);

/* Runs a scenario of the logical mode and fills the result */
void logical_run(const lab_scenario *scenario, const char *folder, uint64_t trace_lines, lab_result *result);
void circle_run(const lab_scenario *scenario, lab_result *result);

#endif
