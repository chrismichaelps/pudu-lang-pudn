/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Reads scenarios. Every field is described once in a table, so checking types,
 * ranges and unknown names is the same everywhere.
 */
#include "scenario.h"

#include <stdlib.h>
#include <string.h>

#include "digest.h"

#define JOIN_DEPTH 4u
#define HOUR_MS 3600000.0
#define NO_LIMIT 1e15

const char *const MODE_NAMES[] = { "logical", "process", "mixed", "network", NULL };
const char *const CATEGORY_NAMES[] = { "functional", "protocol", "network", "security", "fuzzing", "stress", "performance", "recovery", "storage",
                                       "interoperability", "long-running", "regression", NULL };
const char *const ROLE_NAMES[] = { "consumer", "producer", "peer", "relay", "replica", "gateway", "directory", "cache", "keeper", "member", NULL };
const char *const BEHAVIOUR_NAMES[] = { "honest", "slow", "unreliable", "corrupt", "substitute", "truncate", "malformed", "replay", "silent", "selective",
                                        "false-offer", "sybil", "compromised", "intruder", "flood", NULL };
const char *const TOPOLOGY_NAMES[] = { "direct", "relay", "multi-relay", "star", "mesh", "partial-mesh", "tree", "hierarchy", "regions", "partitioned",
                                       "dynamic", "directory", "circle", NULL };
const char *const FAULT_NAMES[] = { "stop", "crash", "restart", "remove", "partition", "heal", "link", "corrupt-storage", "truncate-storage", "fill-storage",
                                    "deny-storage", "allow-storage", "expire-certificate", "drain", NULL };
const char *const INVARIANT_NAMES[] = { "verified-only", "identity", "authorized", "recovers", "honest-restart", "within-limits", "valid-transitions",
                                        "converges", "stays-alive", "leaves-nothing", "revocation", NULL };
const char *const DEFECT_NAMES[] = { "no-verify", "no-limits", "trust-disk", "no-auth", "keep-repeats", NULL };
static const char *const ORDER_NAMES[] = { "random", "sequential", "rarest", NULL };

#define PROFILE(name, about, size, ...) { name, about, { .mtu = (size), .burst_length = 8u, __VA_ARGS__ } }
const lab_profile PROFILES[] = {
  PROFILE("localhost", "One computer", 16384u, .latency = 25u),
  PROFILE("lan", "One office", 1500u, .bandwidth = 125000000u, .latency = 300u, .jitter = 100u),
  PROFILE("residential", "A home line", 1500u, .bandwidth = 6250000u, .latency = 12000u, .jitter = 4000u, .loss = 0.001, .queue = 262144u),
  PROFILE("regional", "Two cities of a region", 1500u, .bandwidth = 12500000u, .latency = 20000u, .jitter = 3000u, .loss = 0.0005),
  PROFILE("intercontinental", "Two continents", 1500u, .bandwidth = 6250000u, .latency = 90000u, .jitter = 10000u, .loss = 0.002),
  PROFILE("satellite", "A distant satellite", 1500u, .bandwidth = 2500000u, .latency = 300000u, .jitter = 30000u, .loss = 0.005),
  PROFILE("unstable", "A line that keeps failing", 1500u, .bandwidth = 500000u, .latency = 80000u, .jitter = 60000u, .loss = 0.03, .burst_loss = 0.02, .cut = 0.002)
};
const uint32_t PROFILE_COUNT = LAB_COUNT(PROFILES);

typedef enum { FIELD_WHOLE, FIELD_WHOLE32, FIELD_MS, FIELD_SHARE, FIELD_YES, FIELD_TEXT, FIELD_KIND, FIELD_KINDS, FIELD_INNER, FIELD_LATER } field_type;

typedef struct field {
  const char *name;
  field_type type;
  size_t offset;
  double least;
  double most;                 /* For text, the room it has */
  const char *const *names;
  const struct field *inner;
} field;

typedef struct {
  char *why;
  char path[200];
} checker;

static int wrong(checker *c, const char *name, const char *what) {
  if (c->why[0] == '\0') {
    (void)lab_format(c->why, 256u, "%s%s%s: %s", c->path, c->path[0] != '\0' ? "." : "", name, what);
  }

  return 0;
}

static int enter(checker *c, const char *name) {
  int was = (int)strlen(c->path);

  (void)lab_format(c->path + was, sizeof(c->path) - (size_t)was, "%s%s", was > 0 ? "." : "", name);

  return was;
}

static int name_index(const char *const *names, const char *text) {
  for (int i = 0; names[i] != NULL; ++i) {
    if (strcmp(names[i], text) == 0) {
      return i;
    }
  }

  return -1;
}

static int read_fields(checker *c, const json *object, const field *fields, void *out);

static int read_field(checker *c, const json *value, const field *f, uint8_t *at) {
  uint64_t whole = 0u;
  double number = value->kind == JSON_NUMBER ? strtod(value->text, NULL) : 0.0;
  char range[96];

  (void)lab_format(range, sizeof(range), "must be from %.15g to %.15g", f->least, f->most);

  switch (f->type) {
    case FIELD_WHOLE: case FIELD_WHOLE32:
      if (!json_is_whole(value, &whole)) {
        return wrong(c, f->name, "must be a whole number");
      }

      if ((double)whole < f->least || (double)whole > f->most) {
        return wrong(c, f->name, range);
      }

      if (f->type == FIELD_WHOLE) {
        memcpy(at, &whole, sizeof(whole));
      } else {
        uint32_t half = (uint32_t)whole;

        memcpy(at, &half, sizeof(half));
      }

      return 1;

    case FIELD_MS: case FIELD_SHARE:
      if (value->kind != JSON_NUMBER) {
        return wrong(c, f->name, "must be a number");
      }

      if (!(number >= f->least && number <= f->most)) {
        return wrong(c, f->name, range);
      }

      whole = (uint64_t)(number * (double)LAB_MS + 0.5);
      memcpy(at, f->type == FIELD_MS ? (const void *)&whole : (const void *)&number, 8u);

      return 1;

    case FIELD_YES: {
      int32_t yes = value->yes;

      memcpy(at, &yes, sizeof(yes));

      return value->kind == JSON_BOOL ? 1 : wrong(c, f->name, "must be true or false");
    }

    case FIELD_TEXT:
      if (value->kind != JSON_STRING || !lab_format((char *)at, (size_t)f->most, "%s", value->text)) {
        return wrong(c, f->name, "must be a text that is not too long");
      }

      lab_clean((char *)at);

      return 1;

    case FIELD_KIND: {
      int index = value->kind == JSON_STRING ? name_index(f->names, value->text) : -1;
      uint32_t kind = (uint32_t)index;

      memcpy(at, &kind, sizeof(kind));

      return index >= 0 ? 1 : wrong(c, f->name, "is not a known kind");
    }

    case FIELD_KINDS: {
      uint32_t kinds = 0u;

      for (const json *m = value->first; m != NULL; m = m->next) {
        int index = value->kind == JSON_ARRAY && m->kind == JSON_STRING ? name_index(f->names, m->text) : -1;

        if (index < 0) {
          return wrong(c, f->name, "has an unknown kind");
        }

        kinds |= 1u << index;
      }

      memcpy(at, &kinds, sizeof(kinds));

      return value->kind == JSON_ARRAY ? 1 : wrong(c, f->name, "must be a list");
    }

    case FIELD_INNER: {
      int was = enter(c, f->name);
      int ok = read_fields(c, value, f->inner, at);

      c->path[ok ? was : (int)strlen(c->path)] = '\0';

      return ok;
    }

    case FIELD_LATER: break;
  }

  return 1;
}

static int read_fields(checker *c, const json *object, const field *fields, void *out) {
  if (object->kind != JSON_OBJECT) {
    return wrong(c, "", "must be an object");
  }

  for (const json *m = object->first; m != NULL; m = m->next) {
    const field *f = fields;

    while (f->name != NULL && strcmp(f->name, m->key) != 0) {
      ++f;
    }

    if (f->name == NULL) {
      return wrong(c, m->key, "is not a known field");
    }

    if (!read_field(c, m, f, (uint8_t *)out + f->offset)) {
      return 0;
    }
  }

  return 1;
}

#define AT(type, member) offsetof(type, member)
#define WHOLE(type, member, name, least, most) { name, FIELD_WHOLE, AT(type, member), least, most, NULL, NULL }
#define WHOLE32(type, member, name, least, most) { name, FIELD_WHOLE32, AT(type, member), least, most, NULL, NULL }
#define MS(type, member, name, most) { name, FIELD_MS, AT(type, member), 0.0, most, NULL, NULL }
#define SHARE(type, member, name) { name, FIELD_SHARE, AT(type, member), 0.0, 1.0, NULL, NULL }
#define YES(type, member, name) { name, FIELD_YES, AT(type, member), 0.0, 0.0, NULL, NULL }
#define TEXT(type, member, name) { name, FIELD_TEXT, AT(type, member), 0.0, sizeof(((type *)0)->member), NULL, NULL }
#define KIND(type, member, name, names) { name, FIELD_KIND, AT(type, member), 0.0, 0.0, names, NULL }
#define KINDS(type, member, name, names) { name, FIELD_KINDS, AT(type, member), 0.0, 0.0, names, NULL }
#define INNER(type, member, name, inner) { name, FIELD_INNER, AT(type, member), 0.0, 0.0, NULL, inner }
#define LATER(name) { name, FIELD_LATER, 0u, 0.0, 0.0, NULL, NULL }
#define END { NULL, FIELD_LATER, 0u, 0.0, 0.0, NULL, NULL }

static const field LINK_FIELDS[] = {
  WHOLE(lab_link, bandwidth, "bandwidth", 0, NO_LIMIT), MS(lab_link, latency, "latencyMs", 60000), MS(lab_link, jitter, "jitterMs", 60000),
  MS(lab_link, ack_delay, "ackDelayMs", 10000), SHARE(lab_link, loss, "loss"), SHARE(lab_link, burst_loss, "burstLoss"),
  WHOLE32(lab_link, burst_length, "burstLength", 1, 10000), WHOLE32(lab_link, drop_every, "dropEvery", 0, 1e9),
  SHARE(lab_link, message_loss, "messageLoss"), SHARE(lab_link, duplicate, "duplicate"), SHARE(lab_link, reorder, "reorder"),
  SHARE(lab_link, corrupt, "corrupt"), SHARE(lab_link, truncate, "truncate"), SHARE(lab_link, cut, "cut"),
  WHOLE32(lab_link, mtu, "mtu", 68, 65535), WHOLE(lab_link, queue, "queueBytes", 0, NO_LIMIT), YES(lab_link, queue_drops, "queueDrops"),
  YES(lab_link, down, "down"), END
};

static const field LINE_FIELDS[] = {
  TEXT(lab_line, from, "from"), TEXT(lab_line, to, "to"), YES(lab_line, one_way, "oneWay"), LATER("profile"), INNER(lab_line, link, "with", LINK_FIELDS), END
};

static const field STORAGE_FIELDS[] = {
  SHARE(lab_storage, read_fail, "readFailure"), SHARE(lab_storage, write_fail, "writeFailure"), SHARE(lab_storage, partial_write, "partialWrite"),
  SHARE(lab_storage, rot, "damage"), MS(lab_storage, read_delay, "readMs", 60000), MS(lab_storage, write_delay, "writeMs", 60000),
  MS(lab_storage, persist_delay, "persistMs", HOUR_MS), WHOLE(lab_storage, capacity, "capacity", 0, NO_LIMIT),
  WHOLE32(lab_storage, cache_blocks, "cacheBlocks", 0, 65536), MS(lab_storage, cache_life, "cacheLifeMs", HOUR_MS), YES(lab_storage, denied, "denied"), END
};

static const field RELAY_FIELDS[] = {
  WHOLE32(lab_relay_limits, connections, "connections", 1, 1e6), WHOLE32(lab_relay_limits, sessions, "sessions", 1, 1e6),
  WHOLE(lab_relay_limits, bandwidth, "bandwidth", 0, NO_LIMIT), WHOLE(lab_relay_limits, queue, "queueBytes", 0, NO_LIMIT),
  MS(lab_relay_limits, idle, "idleMs", HOUR_MS),
  MS(lab_relay_limits, lifetime, "lifetimeMs", 24 * HOUR_MS), WHOLE(lab_relay_limits, request, "requestBytes", 0, NO_LIMIT),
  MS(lab_relay_limits, certificate, "certificateMs", 24 * HOUR_MS),
  WHOLE32(lab_relay_limits, host_connections, "connectionsPerHost", 1, 1e6), END
};

static const field GROUP_FIELDS[] = {
  TEXT(lab_group, name, "group"), TEXT(lab_group, implementation, "implementation"), WHOLE32(lab_group, count, "count", 1, LAB_NODES),
  KINDS(lab_group, roles, "roles", ROLE_NAMES), KINDS(lab_group, defects, "defects", DEFECT_NAMES),
  KIND(lab_group, behaviour, "behaviour", BEHAVIOUR_NAMES), SHARE(lab_group, misbehaves, "misbehaves"), YES(lab_group, hidden, "hidden"),
  YES(lab_group, no_link, "withoutLink"), WHOLE32(lab_group, region, "region", 0, 63), WHOLE(lab_group, upload, "upload", 0, NO_LIMIT),
  WHOLE(lab_group, download, "download", 0, NO_LIMIT), MS(lab_group, start, "startMs", HOUR_MS), MS(lab_group, spread, "spreadMs", HOUR_MS),
  SHARE(lab_group, holds, "holds"), INNER(lab_group, storage, "storage", STORAGE_FIELDS), INNER(lab_group, relay, "relay", RELAY_FIELDS), END
};

static const field FAULT_FIELDS[] = {
  KIND(lab_fault, action, "action", FAULT_NAMES), MS(lab_fault, at, "atMs", 24 * HOUR_MS), MS(lab_fault, every, "everyMs", HOUR_MS),
  MS(lab_fault, until, "untilMs", 24 * HOUR_MS), MS(lab_fault, lasts, "forMs", HOUR_MS), TEXT(lab_fault, group, "group"),
  WHOLE32(lab_fault, count, "count", 1, LAB_NODES), SHARE(lab_fault, share, "share"), SHARE(lab_fault, damage, "damage"),
  YES(lab_fault, one_way, "oneWay"), LATER("sides"), LATER("line"), END
};

static const field EXPECT_FIELDS[] = {
  TEXT(lab_expect, metric, "metric"), { "min", FIELD_SHARE, AT(lab_expect, least), -1e18, 1e18, NULL, NULL },
  { "max", FIELD_SHARE, AT(lab_expect, most), -1e18, 1e18, NULL, NULL }, END
};

static const field TOPOLOGY_FIELDS[] = {
  KIND(lab_topology, kind, "kind", TOPOLOGY_NAMES), WHOLE32(lab_topology, degree, "degree", 1, 256), WHOLE32(lab_topology, regions, "regions", 1, 64),
  MS(lab_topology, rewire, "rewireMs", HOUR_MS), END
};

static const field LIMIT_FIELDS[] = {
  WHOLE32(lab_limits, connections, "connections", 1, 64), WHOLE32(lab_limits, inbound, "inbound", 1, 65535), WHOLE32(lab_limits, window, "window", 1, 256),
  MS(lab_limits, request_timeout, "requestTimeoutMs", HOUR_MS), MS(lab_limits, handshake_timeout, "handshakeTimeoutMs", HOUR_MS),
  WHOLE(lab_limits, events, "events", 1, 1e10), WHOLE(lab_limits, memory, "memory", 1048576, NO_LIMIT), WHOLE(lab_limits, processor, "processorSeconds", 1, 86400),
  WHOLE(lab_limits, open_files, "openFiles", 32, 65536), WHOLE(lab_limits, file_bytes, "fileBytes", 0, NO_LIMIT), WHOLE(lab_limits, output, "outputBytes", 1024, 1e9), END
};

static const field OBJECT_FIELDS[] = {
  WHOLE(lab_scenario, object_bytes, "size", 1, NO_LIMIT), WHOLE(lab_scenario, block_bytes, "blockSize", 64, 4194304),
  KIND(lab_scenario, order, "order", ORDER_NAMES), TEXT(lab_scenario, external, "link"), END
};

static const field UPDATE_FIELDS[] = {
  WHOLE32(lab_scenario, updates, "count", 1, 1024), MS(lab_scenario, update_every, "everyMs", HOUR_MS), END
};

static const field SCENARIO_FIELDS[] = {
  LATER("schema"), TEXT(lab_scenario, id, "id"), TEXT(lab_scenario, title, "title"), KIND(lab_scenario, category, "category", CATEGORY_NAMES),
  KIND(lab_scenario, mode, "mode", MODE_NAMES), WHOLE(lab_scenario, seed, "seed", 0, 9007199254740991.0), MS(lab_scenario, timeout, "timeoutMs", 24 * HOUR_MS),
  { "object", FIELD_INNER, 0u, 0.0, 0.0, NULL, OBJECT_FIELDS }, { "updates", FIELD_INNER, 0u, 0.0, 0.0, NULL, UPDATE_FIELDS },
  INNER(lab_scenario, topology, "topology", TOPOLOGY_FIELDS), INNER(lab_scenario, limits, "limits", LIMIT_FIELDS),
  YES(lab_scenario, strict_isolation, "isolated"), YES(lab_scenario, native_network, "nativeNetwork"),
  KINDS(lab_scenario, invariants, "invariants", INVARIANT_NAMES), LATER("participants"), LATER("links"), LATER("faults"), LATER("expect"), END
};

int scenario_group(const lab_scenario *s, const char *name) {
  for (uint32_t i = 0u; i < s->group_count; ++i) {
    if (strcmp(s->groups[i].name, name) == 0) {
      return (int)i;
    }
  }

  return -1;
}

uint32_t scenario_group_of(const lab_scenario *s, uint32_t node) {
  uint32_t g = 0u;

  while (g + 1u < s->group_count && node >= s->groups[g + 1u].first) {
    ++g;
  }

  return g;
}

const lab_link *scenario_line(const lab_scenario *s, uint32_t from, uint32_t to) {
  const char *a = s->groups[from].name;
  const char *b = s->groups[to].name;

  for (uint32_t i = s->line_count; i-- > 1u;) {
    const lab_line *line = &s->lines[i];
    int ahead = (line->from[0] == '\0' || strcmp(line->from, a) == 0) && (line->to[0] == '\0' || strcmp(line->to, b) == 0);
    int back = !line->one_way && (line->from[0] == '\0' || strcmp(line->from, b) == 0) && (line->to[0] == '\0' || strcmp(line->to, a) == 0);

    if (ahead || back) {
      return &line->link;
    }
  }

  return &s->lines[0].link;
}

static int read_line(checker *c, const json *value, lab_line *line) {
  const json *profile = json_get(value, "profile");
  uint32_t i = 0u;

  while (profile != NULL && profile->kind == JSON_STRING && i < PROFILE_COUNT && strcmp(PROFILES[i].name, profile->text) != 0) {
    ++i;
  }

  if (profile != NULL && (profile->kind != JSON_STRING || i == PROFILE_COUNT)) {
    return wrong(c, "profile", "is not a known profile");
  }

  line->link = PROFILES[i].link;

  return read_fields(c, value, LINE_FIELDS, line);
}

typedef int (*item_reader)(checker *c, lab_scenario *s, const json *value);

static int read_list(checker *c, lab_scenario *s, const char *name, uint32_t most, item_reader read_item) {
  const json *list = json_get(s->source, name);
  uint32_t i = 0u;

  if (list != NULL && list->kind != JSON_ARRAY) {
    return wrong(c, name, "must be a list");
  }

  for (const json *m = list != NULL ? list->first : NULL; m != NULL; m = m->next, ++i) {
    char part[48];

    (void)lab_format(part, sizeof(part), "%s[%u]", name, i);

    if (i >= most) {
      return wrong(c, name, "is too long");
    }

    int was = enter(c, part);

    if (!read_item(c, s, m)) {
      return 0;
    }

    c->path[was] = '\0';
  }

  return 1;
}

static int read_group(checker *c, lab_scenario *s, const json *value) {
  lab_group *g = &s->groups[s->group_count];

  *g = (lab_group){ .implementation = "model", .count = 1u, .misbehaves = 1.0, .holds = 1.0, .first = s->node_count,
                    .relay = { .connections = 512u, .sessions = 256u, .idle = 60u * LAB_SECOND, .host_connections = 32u } };

  if (!read_fields(c, value, GROUP_FIELDS, g)) {
    return 0;
  }

  if (g->name[0] == '\0' || scenario_group(s, g->name) >= 0) {
    return wrong(c, "group", "needs a name that no other group has");
  }

  if (g->roles == 0u) {
    return wrong(c, "roles", "names no role");
  }

  s->node_count += g->count;
  s->group_count++;

  return s->node_count <= LAB_NODES ? 1 : wrong(c, "count", "makes too many participants");
}

static int known_group(checker *c, const lab_scenario *s, const char *field_name, const char *name) {
  return name[0] == '\0' || scenario_group(s, name) >= 0 ? 1 : wrong(c, field_name, "is not a group of this scenario");
}

static int read_link_item(checker *c, lab_scenario *s, const json *value) {
  lab_line line;

  memset(&line, 0, sizeof(line));

  if (!read_line(c, value, &line) || !known_group(c, s, "from", line.from) || !known_group(c, s, "to", line.to)) {
    return 0;
  }

  s->lines[line.from[0] == '\0' && line.to[0] == '\0' ? 0u : s->line_count++] = line;

  return 1;
}

static int read_sides(checker *c, lab_scenario *s, const json *sides, lab_fault *f) {
  uint8_t side = 0u;

  memset(f->side, LAB_NO_GROUP, sizeof(f->side));

  for (const json *m = sides != NULL && sides->kind == JSON_ARRAY ? sides->first : NULL; m != NULL; m = m->next, ++side) {
    for (const json *name = m->kind == JSON_ARRAY ? m->first : NULL; name != NULL; name = name->next) {
      int g = name->kind == JSON_STRING ? scenario_group(s, name->text) : -1;

      if (g < 0 || side >= LAB_GROUPS) {
        return wrong(c, "sides", "names an unknown group");
      }

      f->side[g] = side;
    }
  }

  return side >= 2u ? 1 : wrong(c, "sides", "must list at least two sides");
}

static int read_fault(checker *c, lab_scenario *s, const json *value) {
  lab_fault *f = &s->faults[s->fault_count++];
  const json *line = json_get(value, "line");

  *f = (lab_fault){ .share = 1.0, .damage = 0.25 };

  if (json_get(value, "action") == NULL) {
    return wrong(c, "action", "is missing");
  }

  if (!read_fields(c, value, FAULT_FIELDS, f) || !known_group(c, s, "group", f->group)) {
    return 0;
  }

  if (f->every > 0u && f->until == 0u) {
    return wrong(c, "untilMs", "is needed with everyMs");
  }

  if (f->action == FAULT_PARTITION && !read_sides(c, s, json_get(value, "sides"), f)) {
    return 0;
  }

  if (f->action == FAULT_LINK) {
    f->has_line = 1;

    return line == NULL ? wrong(c, "line", "is missing")
                        : read_line(c, line, &f->line) && known_group(c, s, "line.from", f->line.from) && known_group(c, s, "line.to", f->line.to);
  }

  return f->group[0] != '\0' || f->action == FAULT_PARTITION || f->action == FAULT_HEAL ? 1 : wrong(c, "group", "is missing");
}

static int read_expect(checker *c, lab_scenario *s, const json *value) {
  lab_expect *e = &s->expects[s->expect_count++];

  *e = (lab_expect){ .least = -1e18, .most = 1e18 };

  return read_fields(c, value, EXPECT_FIELDS, e) && (e->metric[0] != '\0' || wrong(c, "metric", "is missing"));
}

/* The largest share of time that bursts of a length can fill is length / (length + 1) */
static int check_bursts(checker *c, const lab_scenario *s) {
  for (uint32_t i = 0u; i < s->line_count + s->fault_count; ++i) {
    const lab_link *l = i < s->line_count ? &s->lines[i].link : &s->faults[i - s->line_count].line.link;

    if (l->burst_loss < 1.0 && l->burst_loss * (l->burst_length + 1.0) > l->burst_length) {
      return wrong(c, "burstLoss", "cannot be reached with bursts as short as burstLength says");
    }
  }

  return 1;
}

static int check_whole(checker *c, const lab_scenario *s) {
  uint32_t roles = 0u;
  uint32_t real = 0u;

  for (uint32_t i = 0u; i < s->group_count; ++i) {
    roles |= s->groups[i].roles;
    real += strcmp(s->groups[i].implementation, "model") != 0 ? s->groups[i].count : 0u;
  }

  if (s->id[0] == '\0' || strspn(s->id, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(s->id)) {
    return wrong(c, "id", "must be of small letters, digits and hyphens");
  }

  if (s->group_count == 0u) {
    return wrong(c, "participants", "is empty");
  }

  if (s->topology.kind == TOPOLOGY_CIRCLE) {
    uint32_t keepers = 0u;
    uint32_t members = 0u;

    for (uint32_t i = 0u; i < s->group_count; ++i) {
      keepers += HAS_ROLE(s->groups[i].roles, ROLE_KEEPER) ? s->groups[i].count : 0u;
      members += HAS_ROLE(s->groups[i].roles, ROLE_MEMBER) ? s->groups[i].count : 0u;
    }

    if (s->mode != MODE_LOGICAL || keepers != 1u || members == 0u) {
      return wrong(c, "participants", "a circle needs the logical mode, one keeper, and at least one member");
    }
  } else if (s->mode != MODE_NETWORK && !HAS_ROLE(roles, ROLE_PRODUCER)) {
    return wrong(c, "participants", "has no producer");
  }

  if (s->mode == MODE_LOGICAL && real > 0u) {
    return wrong(c, "participants", "names an implementation in a logical scenario");
  }

  if (s->mode != MODE_LOGICAL && real == 0u) {
    return wrong(c, "participants", "names no implementation to run");
  }

  if (s->mode == MODE_PROCESS && real != s->node_count) {
    return wrong(c, "participants", "mixes models into a process scenario");
  }

  if (s->mode != MODE_LOGICAL && real > 64u) {
    return wrong(c, "participants", "would start more than 64 processes");
  }

  if ((s->mode == MODE_NETWORK) != (s->external[0] != '\0')) {
    return wrong(c, "object.link", "belongs to the network mode, and only there");
  }

  if (s->object_bytes / s->block_bytes >= 65536u) {
    return wrong(c, "object", "has more than 65536 blocks");
  }

  if (s->updates == 0u && (s->invariants >> INVARIANT_CONVERGES & 1u) != 0u) {
    return wrong(c, "invariants", "has converges, which needs updates to spread");
  }

  return s->timeout > 0u ? check_bursts(c, s) : wrong(c, "timeoutMs", "must be more than 0");
}

lab_scenario *scenario_from(json *document, char why[256]) {
  lab_scenario *s = (lab_scenario *)lab_alloc(1u, sizeof(*s));
  checker c = { why, "" };
  lab_text text = { NULL, 0u, 0u };

  why[0] = '\0';
  s->source = document;
  s->seed = 1u;
  s->timeout = 600u * LAB_SECOND;
  s->object_bytes = 1048576u;
  s->block_bytes = 16384u;
  s->topology = (lab_topology){ TOPOLOGY_DIRECT, 8u, 4u, 5u * LAB_SECOND };
  s->limits = (lab_limits){ .connections = 8u, .inbound = 128u, .window = 16u, .request_timeout = 20u * LAB_SECOND, .handshake_timeout = 5u * LAB_SECOND,
                            .events = 400000000u, .memory = 1073741824u, .processor = 600u, .open_files = 1024u, .output = 1048576u };
  s->lines[0].link = PROFILES[0].link;
  s->line_count = 1u;
  s->invariants = 1u << INVARIANT_VERIFIED_ONLY | 1u << INVARIANT_IDENTITY | 1u << INVARIANT_AUTHORIZED | 1u << INVARIANT_LIMITS | 1u << INVARIANT_TRANSITIONS;

  if (document->kind != JSON_OBJECT) {
    (void)wrong(&c, "", "a scenario must be an object");
  } else if (json_num(document, "schema", 0.0) != (double)LAB_SCHEMA) {
    (void)wrong(&c, "schema", "must be 1");
  } else if (read_fields(&c, document, SCENARIO_FIELDS, s) && read_list(&c, s, "participants", LAB_GROUPS, read_group) &&
             read_list(&c, s, "links", LAB_LINKS - 1u, read_link_item) && read_list(&c, s, "faults", LAB_FAULTS, read_fault) &&
             read_list(&c, s, "expect", LAB_EXPECTS, read_expect) && check_whole(&c, s)) {
    /* Steps of a session are checked in the logical mode */
    if (s->mode != MODE_LOGICAL && json_get(document, "invariants") == NULL) {
      s->invariants &= ~(1u << INVARIANT_TRANSITIONS);
    }

    json_write(&text, document, 0);
    sha256_hex(text.data, text.len, s->fingerprint);
    lab_text_free(&text);

    return s;
  }

  scenario_free(s);

  return NULL;
}

/* What a document extends comes first, then what it includes, then its own words */
static json *join_at(const char *path, uint32_t depth, char why[256]) {
  char inner_why[160];
  char folder[LAB_PATH_BYTES];
  json *own = json_load(path, inner_why);

  if (own == NULL || own->kind != JSON_OBJECT || depth > JOIN_DEPTH) {
    (void)lab_format(why, 256u, "%s: %s", path, own == NULL ? inner_why : depth > JOIN_DEPTH ? "extends too deeply" : "must be an object");
    json_free(own);

    return NULL;
  }

  (void)lab_format(folder, sizeof(folder), "%s", path);

  char *slash = strrchr(folder, '/');

  (void)lab_format(slash != NULL ? slash : folder, 2u, "%s", slash != NULL ? "" : ".");

  json *whole = json_new(JSON_OBJECT);
  json *named = json_new(JSON_ARRAY);
  const json *extends = json_get(own, "extends");
  const json *include = json_get(own, "include");

  if (extends != NULL) {
    json_add(named, json_clone(extends));
  }

  for (const json *m = include != NULL && include->kind == JSON_ARRAY ? include->first : NULL; m != NULL; m = m->next) {
    json_add(named, json_clone(m));
  }

  for (const json *m = named->first; m != NULL && whole != NULL; m = m->next) {
    char next[LAB_PATH_BYTES];
    json *part = NULL;

    if (m->kind == JSON_STRING && m->text[0] != '/' && strstr(m->text, "..") == NULL) {
      lab_join(next, folder, m->text);
      part = join_at(next, depth + 1u, why);
    } else {
      (void)lab_format(why, 256u, "%s: names a file outside its folder", path);
    }

    if (part == NULL) {
      json_free(whole);
      whole = NULL;
    } else {
      json_merge(whole, part);
      json_free(part);
    }
  }

  for (const json *m = own->first; m != NULL && whole != NULL; m = m->next) {
    if (strcmp(m->key, "extends") != 0 && strcmp(m->key, "include") != 0) {
      json *one = json_new(JSON_OBJECT);

      json_set(one, m->key, json_clone(m));
      json_merge(whole, one);
      json_free(one);
    }
  }

  json_free(named);
  json_free(own);

  return whole;
}

json *scenario_join(const char *path, char why[256]) { return join_at(path, 0u, why); }

/* Replaces an item at its place in the list */
static void replace_item(json *item, const json *value) {
  json *fresh = json_clone(value);
  json old = *item;

  *item = *fresh;
  item->next = old.next;
  item->key = old.key;
  old.next = NULL;
  old.key = fresh->key;
  *fresh = old;
  json_free(fresh);
}

static int change_at(json *at, const char *place, const json *value) {
  char name[LAB_NAME_BYTES];
  size_t len = strcspn(place, ".");
  const char *rest = place[len] == '.' ? place + len + 1u : NULL;
  int changed = 0;

  if (len == 0u || len >= sizeof(name)) {
    return 0;
  }

  (void)lab_format(name, sizeof(name), "%.*s", (int)len, place);

  if (at->kind == JSON_OBJECT) {
    json *next = (json *)(uintptr_t)json_get(at, name);

    if (rest == NULL) {
      json_set(at, name, json_clone(value));

      return 1;
    }

    /* A place that does not exist yet is an object; whether it may exist is checked later */
    return change_at(next != NULL ? next : json_set(at, name, json_new(JSON_OBJECT)), rest, value);
  }

  uint32_t number = 0u;

  for (json *item = at->kind == JSON_ARRAY ? at->first : NULL; item != NULL; item = item->next) {
    char here[16];

    (void)lab_format(here, sizeof(here), "%u", number++);

    if (strcmp(name, "*") == 0 || strcmp(name, here) == 0) {
      if (rest == NULL) {
        replace_item(item, value);
        changed = 1;
      } else {
        changed |= change_at(item, rest, value);
      }
    }
  }

  return changed;
}

int scenario_change(json *document, const char *place, const char *value, char why[256]) {
  char reason[160];
  json *read = json_read(value, strlen(value), reason);

  if (read == NULL) {
    read = json_text(value);
  }

  int changed = document->kind == JSON_OBJECT && change_at(document, place, read);

  json_free(read);

  if (!changed) {
    (void)lab_format(why, 256u, "there is no place %.100s in this scenario", place);
  }

  return changed ? 0 : -1;
}

lab_scenario *scenario_load(const char *path, char why[256]) {
  json *document = scenario_join(path, why);

  return document != NULL ? scenario_from(document, why) : NULL;
}

/* The settings of a scenario and the kinds of experiment that carry them out */

#define IN_MODEL 1u
#define IN_PEERS 2u              /* The laboratory's own participants over real sockets */
#define IN_PROGRAMS 4u

static const struct { const char *in; const char *name; uint32_t where; } SETTINGS[] = {
  { "relay", "queueBytes", IN_MODEL }, { "relay", "requestBytes", IN_MODEL }, { "relay", "connectionsPerHost", IN_MODEL },
  { "relay", "connections", IN_MODEL | IN_PEERS }, { "relay", "sessions", IN_MODEL | IN_PEERS }, { "relay", "lifetimeMs", IN_MODEL | IN_PEERS },
  { "relay", "certificateMs", IN_MODEL | IN_PEERS }, { "relay", "idleMs", IN_PEERS },
  { "storage", "readFailure", IN_MODEL }, { "storage", "writeFailure", IN_MODEL }, { "storage", "partialWrite", IN_MODEL }, { "storage", "damage", IN_MODEL },
  { "storage", "readMs", IN_MODEL }, { "storage", "writeMs", IN_MODEL }, { "storage", "persistMs", IN_MODEL }, { "storage", "capacity", IN_MODEL | IN_PROGRAMS },
  { "storage", "cacheBlocks", IN_MODEL }, { "storage", "cacheLifeMs", IN_MODEL }, { "storage", "denied", IN_MODEL },
  { NULL, "region", IN_MODEL }, { NULL, "holds", IN_MODEL }, { NULL, "misbehaves", IN_MODEL | IN_PEERS },
  { NULL, "defects", IN_MODEL | IN_PEERS }, { NULL, "download", IN_MODEL | IN_PROGRAMS }
};

static const struct { const char *in; const char *name; uint32_t where; } WHOLES[] = {
  { "limits", "connections", IN_MODEL }, { "limits", "inbound", IN_MODEL }, { "limits", "window", IN_MODEL }, { "limits", "requestTimeoutMs", IN_MODEL },
  { "limits", "handshakeTimeoutMs", IN_MODEL }, { "limits", "events", IN_MODEL }, { "limits", "memory", IN_PROGRAMS }, { "limits", "processorSeconds", IN_PROGRAMS },
  { "limits", "openFiles", IN_PROGRAMS }, { "limits", "fileBytes", IN_PROGRAMS }, { "limits", "outputBytes", IN_PROGRAMS },
  { "topology", "degree", IN_MODEL }, { "topology", "regions", IN_MODEL }, { "topology", "rewireMs", IN_MODEL }, { "object", "order", IN_MODEL }
};

static void tell_unused(lab_text *out, const char *of, const char *in, const char *name) {
  lab_printf(out, "%s%s%s%s%s%s", out->len > 0u ? ", " : "", of, of[0] != '\0' ? "." : "", in != NULL ? in : "", in != NULL ? "." : "", name);
}

void scenario_unused(const lab_scenario *s, lab_text *out) {
  const json *groups = json_get(s->source, "participants");
  uint32_t mode = s->mode == MODE_LOGICAL ? IN_MODEL : IN_PEERS | IN_PROGRAMS;
  uint32_t number = 0u;

  for (uint32_t i = 0u; i < LAB_COUNT(WHOLES); ++i) {
    if (json_get(json_get(s->source, WHOLES[i].in), WHOLES[i].name) != NULL && (WHOLES[i].where & mode) == 0u) {
      tell_unused(out, "", WHOLES[i].in, WHOLES[i].name);
    }
  }

  for (const json *g = groups != NULL ? groups->first : NULL; g != NULL && number < s->group_count; g = g->next, ++number) {
    uint32_t here = s->mode == MODE_LOGICAL ? IN_MODEL : strcmp(s->groups[number].implementation, "model") == 0 ? IN_PEERS : IN_PROGRAMS;

    for (uint32_t i = 0u; i < LAB_COUNT(SETTINGS); ++i) {
      const json *place = SETTINGS[i].in != NULL ? json_get(g, SETTINGS[i].in) : g;

      if (json_get(place, SETTINGS[i].name) != NULL && (SETTINGS[i].where & here) == 0u) {
        tell_unused(out, s->groups[number].name, SETTINGS[i].in, SETTINGS[i].name);
      }
    }
  }
}

void scenario_free(lab_scenario *s) {
  if (s != NULL) {
    json_free(s->source);
    lab_free(s);
  }
}
