/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The scenario: everything an experiment is made of, checked once and then
 * never changed. Whoever runs it reads this and nothing else.
 */
#ifndef LAB_SCENARIO_H
#define LAB_SCENARIO_H

#include "json.h"

#define LAB_SCHEMA 1u
#define LAB_NAME_BYTES 64u
#define LAB_GROUPS 32u
#define LAB_LINKS 64u
#define LAB_FAULTS 64u
#define LAB_EXPECTS 32u
#define LAB_NODES 200000u
#define LAB_NO_GROUP 0xffu

/* Each list of names below is in the order of its kinds */
typedef enum { MODE_LOGICAL, MODE_PROCESS, MODE_MIXED, MODE_NETWORK } mode_kind;

typedef enum {
  CATEGORY_FUNCTIONAL, CATEGORY_PROTOCOL, CATEGORY_NETWORK, CATEGORY_SECURITY, CATEGORY_FUZZING, CATEGORY_STRESS,
  CATEGORY_PERFORMANCE, CATEGORY_RECOVERY, CATEGORY_STORAGE, CATEGORY_INTEROPERABILITY, CATEGORY_LONG, CATEGORY_REGRESSION
} category_kind;

typedef enum {
  ROLE_CONSUMER, ROLE_PRODUCER, ROLE_PEER, ROLE_RELAY, ROLE_REPLICA, ROLE_GATEWAY, ROLE_DIRECTORY, ROLE_CACHE, ROLE_KEEPER, ROLE_MEMBER
} role_kind;
#define HAS_ROLE(roles, role) (((roles) >> (role) & 1u) != 0u)
/* Those who want the whole object */
#define ROLES_FETCHING (1u << ROLE_CONSUMER | 1u << ROLE_PEER | 1u << ROLE_REPLICA | 1u << ROLE_GATEWAY | 1u << ROLE_CACHE)

typedef enum {
  BEHAVIOUR_HONEST, BEHAVIOUR_SLOW, BEHAVIOUR_UNRELIABLE, BEHAVIOUR_CORRUPT, BEHAVIOUR_SUBSTITUTE, BEHAVIOUR_TRUNCATE,
  BEHAVIOUR_MALFORMED, BEHAVIOUR_REPLAY, BEHAVIOUR_SILENT, BEHAVIOUR_SELECTIVE, BEHAVIOUR_FALSE_OFFER, BEHAVIOUR_SYBIL,
  BEHAVIOUR_COMPROMISED, BEHAVIOUR_INTRUDER, BEHAVIOUR_FLOOD, BEHAVIOUR_COUNT
} behaviour_kind;

typedef enum {
  TOPOLOGY_DIRECT, TOPOLOGY_RELAY, TOPOLOGY_MULTI_RELAY, TOPOLOGY_STAR, TOPOLOGY_MESH, TOPOLOGY_PARTIAL_MESH, TOPOLOGY_TREE,
  TOPOLOGY_HIERARCHY, TOPOLOGY_REGIONS, TOPOLOGY_PARTITIONED, TOPOLOGY_DYNAMIC, TOPOLOGY_DIRECTORY, TOPOLOGY_CIRCLE, TOPOLOGY_COUNT
} topology_kind;

typedef enum {
  FAULT_STOP, FAULT_CRASH, FAULT_RESTART, FAULT_REMOVE, FAULT_PARTITION, FAULT_HEAL, FAULT_LINK, FAULT_CORRUPT_STORAGE,
  FAULT_TRUNCATE_STORAGE, FAULT_FILL_STORAGE, FAULT_DENY_STORAGE, FAULT_ALLOW_STORAGE, FAULT_EXPIRE_CERTIFICATE, FAULT_DRAIN, FAULT_COUNT
} fault_kind;

typedef enum {
  INVARIANT_VERIFIED_ONLY, INVARIANT_IDENTITY, INVARIANT_AUTHORIZED, INVARIANT_RECOVERS, INVARIANT_HONEST_RESTART, INVARIANT_LIMITS,
  INVARIANT_TRANSITIONS, INVARIANT_CONVERGES, INVARIANT_ALIVE, INVARIANT_CLEAN, INVARIANT_REVOCATION, INVARIANT_COUNT
} invariant_kind;

/* What a laboratory node does wrong on purpose, to show that a check notices */
typedef enum { DEFECT_NO_VERIFY, DEFECT_NO_LIMITS, DEFECT_TRUST_DISK, DEFECT_NO_AUTH, DEFECT_KEEP_REPEATS } defect_kind;

typedef enum { ORDER_RANDOM, ORDER_SEQUENTIAL, ORDER_RAREST } order_kind;

extern const char *const MODE_NAMES[];
extern const char *const CATEGORY_NAMES[];
extern const char *const ROLE_NAMES[];
extern const char *const BEHAVIOUR_NAMES[];
extern const char *const TOPOLOGY_NAMES[];
extern const char *const FAULT_NAMES[];
extern const char *const INVARIANT_NAMES[];
extern const char *const DEFECT_NAMES[];

/* One direction of a line between two participants. Shares go from 0 to 1. */
typedef struct {
  uint64_t bandwidth;      /* Bytes per second, 0 for no limit */
  uint64_t latency;        /* Microseconds, one way */
  uint64_t jitter;
  uint64_t ack_delay;
  double loss;             /* Packets; the transport sends them again */
  double burst_loss;       /* Share of time spent in a burst in which every packet is lost */
  uint32_t burst_length;   /* Packets in a burst, on average */
  uint32_t drop_every;     /* Every nth packet is lost, 0 for none */
  double message_loss;     /* Whole messages, which nothing sends again */
  double duplicate;
  double reorder;
  double corrupt;
  double truncate;
  double cut;              /* Chance that a message ends its connection */
  uint32_t mtu;
  uint64_t queue;          /* Bytes that may wait, 0 for no limit */
  int32_t queue_drops;     /* 1 loses what does not fit, 0 makes it wait */
  int32_t down;
} lab_link;

typedef struct {
  double read_fail;
  double write_fail;
  double partial_write;
  double rot;              /* Chance that a stored block is damaged when it is read */
  uint64_t read_delay;
  uint64_t write_delay;
  uint64_t persist_delay;  /* A crash loses what was written within this time */
  uint64_t capacity;       /* Bytes, 0 for no limit */
  uint32_t cache_blocks;   /* A cache drops blocks beyond this many, 0 keeps all */
  uint64_t cache_life;     /* and those older than this, 0 for never */
  int32_t denied;
} lab_storage;

typedef struct {
  uint32_t connections;
  uint32_t sessions;
  uint64_t bandwidth;
  uint64_t queue;
  uint64_t idle;
  uint64_t lifetime;
  uint64_t request;        /* Largest message carried, in bytes */
  uint64_t certificate;    /* Valid for this long, 0 for ever */
  uint32_t host_connections;
} lab_relay_limits;

typedef struct {
  char name[LAB_NAME_BYTES];
  char implementation[LAB_NAME_BYTES]; /* "model", or the name of an adapter */
  uint32_t count;
  uint32_t first;          /* Number of its first participant */
  uint32_t roles;
  uint32_t defects;
  behaviour_kind behaviour;
  double misbehaves;       /* Share of the occasions on which a behaviour shows */
  int32_t hidden;          /* Behind an address translation: reached through a relay only */
  int32_t no_link;         /* Never got the link */
  uint32_t region;
  uint64_t upload;
  uint64_t download;
  uint64_t start;
  uint64_t spread;         /* They start over this long */
  double holds;            /* Share of the blocks a producer has */
  lab_storage storage;
  lab_relay_limits relay;
} lab_group;

typedef struct {
  char from[LAB_NAME_BYTES];
  char to[LAB_NAME_BYTES];
  int32_t one_way;
  lab_link link;
} lab_line;

typedef struct {
  fault_kind action;
  uint64_t at;
  uint64_t every;          /* Again and again, until */
  uint64_t until;
  uint64_t lasts;          /* Undone after this long, 0 for never */
  char group[LAB_NAME_BYTES];
  uint32_t count;          /* How many of the group, 0 for the share */
  double share;
  double damage;           /* Share of the stored blocks */
  uint8_t side[LAB_GROUPS];
  int32_t one_way;
  int32_t has_line;
  lab_line line;
} lab_fault;

typedef struct {
  char metric[LAB_NAME_BYTES];
  double least;
  double most;
} lab_expect;

typedef struct {
  topology_kind kind;
  uint32_t degree;
  uint32_t regions;
  uint64_t rewire;
} lab_topology;

typedef struct {
  uint32_t connections;    /* A downloader keeps this many */
  uint32_t inbound;
  uint32_t window;
  uint64_t request_timeout;
  uint64_t handshake_timeout;
  uint64_t events;         /* The simulation gives up beyond this many */
  uint64_t memory;         /* The rest are for real processes */
  uint64_t processor;
  uint64_t open_files;
  uint64_t file_bytes;
  uint64_t output;
} lab_limits;

typedef struct {
  char id[LAB_NAME_BYTES];
  char title[256];
  category_kind category;
  mode_kind mode;
  uint64_t seed;
  uint64_t timeout;        /* Microseconds of simulated time, or of the clock for processes */
  uint64_t object_bytes;
  uint64_t block_bytes;
  char external[512];      /* A link to something outside, for the network mode */
  uint32_t updates;        /* Events that participants tell each other */
  uint64_t update_every;
  order_kind order;
  int32_t strict_isolation;
  int32_t native_network;
  lab_topology topology;
  lab_limits limits;
  uint32_t group_count;
  uint32_t node_count;
  lab_group groups[LAB_GROUPS];
  uint32_t line_count;     /* The first is for everybody no other names */
  lab_line lines[LAB_LINKS];
  uint32_t fault_count;
  lab_fault faults[LAB_FAULTS];
  uint32_t invariants;
  uint32_t expect_count;
  lab_expect expects[LAB_EXPECTS];
  json *source;            /* The document after joining, as it can be run again */
  char fingerprint[65];
} lab_scenario;

/* The document with everything it extends and includes, not checked yet */
json *scenario_join(const char *path, char why[256]);

/*
 * Changes one place of a document, such as participants.1.count. Lists are
 * walked by number, or by * for each of their items. The value is JSON, or a word.
 */
int scenario_change(json *document, const char *place, const char *value, char why[256]);

/* Joins, then checks every field */
lab_scenario *scenario_load(const char *path, char why[256]);
lab_scenario *scenario_from(json *document, char why[256]);
void scenario_free(lab_scenario *scenario);
/* Lists the settings of the document that have no effect in its mode */
void scenario_unused(const lab_scenario *scenario, lab_text *out);
int scenario_group(const lab_scenario *scenario, const char *name);
uint32_t scenario_group_of(const lab_scenario *scenario, uint32_t node);
/* The line from one group to another */
const lab_link *scenario_line(const lab_scenario *scenario, uint32_t from, uint32_t to);

/* Named conditions to begin from. They are settings, not a claim about real lines. */
typedef struct {
  const char *name;
  const char *about;
  lab_link link;
} lab_profile;
extern const lab_profile PROFILES[];
extern const uint32_t PROFILE_COUNT;

#endif
