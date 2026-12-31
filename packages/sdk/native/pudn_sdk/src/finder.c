/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Finds peers beyond this network. Decides which objects the directory should
 * offer or look for, asks the router for a way in, and remembers good nodes.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "engine.h"

#define NODES_FILE "directory"
#define OFFER_MS (10u * 60u * 1000u)  /* Records elsewhere last three times this */
#define LOOK_MIN_MS 4000u
#define LOOK_MAX_MS 60000u
#define LOOK_BUSY_MS (5u * 60u * 1000u)

typedef struct {
  provider_kind provider;
  peer_kind peer;
} provider_peer;

static const provider_peer PROVIDER_PEERS[] = { { PROVIDER_PEER, PEER_DIRECT }, { PROVIDER_RELAY, PEER_RELAY } };

/* Port that people outside this network would use */
static uint16_t outside_port(const pudn_session *s) {
  pudn_endpoint ep;

  if (s->advertise[0] != '\0' && pudn_endpoint_parse(s->advertise, &ep) == PUDN_PLAYER_OK) {
    return ep.port;
  }

  uint16_t mapped = sdk_router_port(s->router);

  return mapped != 0u ? mapped : s->peer_port;
}

/* Whether this object has something to ask, and when to ask again */
static int plan(sdk_object *o, uint64_t now, directory_task *task) {
  int offered = sdk_object_is_offered(o);
  uint16_t port = outside_port(o->session);
  int due = 0;

  pthread_mutex_lock(&o->lock);

  int known = o->link.root_hex[0] != '\0' && !o->paused && !o->removed && o->state != PUDN_STATE_ERROR;
  int shared = o->place == PLACE_SHARED;
  int missing = o->place != PLACE_NONE ? o->place != PLACE_OURS : o->desc == NULL || (o->done_blocks < o->desc->block_count && o->state != PUDN_STATE_PARTIAL);
  int changed = offered && (!o->was_offered || o->offered_port != port);

  if (known && (offered || missing) && (now >= o->look_at || changed) &&
      (o->has_key || sdk_relay_directory_key(o->link.root_hex, o->look_key) == PUDN_SDK_OK)) {
    due = 1;
    o->has_key = 1;
    o->was_offered = offered;
    o->offered_port = port;
    o->look_wait = o->look_wait == 0u ? LOOK_MIN_MS : o->look_wait * 2u < LOOK_MAX_MS ? o->look_wait * 2u : LOOK_MAX_MS;
    o->look_at = now + (!missing ? OFFER_MS : shared || o->workers > 0u ? LOOK_BUSY_MS : o->look_wait);
    memcpy(task->key, o->look_key, sizeof(task->key));
    task->offer = offered;
    task->kind = PROVIDER_PEER;
    task->port = port;
  }

  if (known && missing && !shared && o->workers == 0u && o->look_at > now + LOOK_MAX_MS) {
    o->look_at = now + LOOK_MIN_MS; /* Everyone left, so do not wait that long */
  }

  pthread_mutex_unlock(&o->lock);

  return due;
}

static int next_task(void *user, uint64_t now, directory_task *task) {
  pudn_session *s = (pudn_session *)user;
  uint32_t count = 0u;
  int due = 0;
  sdk_object **list = sdk_object_meetings(s, &count);

  for (uint32_t i = 0u; i < count && !due; ++i) {
    due = plan(list[i], now, task);
  }

  sdk_object_snapshot_free(list, count);

  return due;
}

static int is_self(pudn_session *s, const char *address) {
  pudn_endpoint ep;
  char seen[PUDN_NET_HOST_BYTES];

  return pudn_endpoint_parse(address, &ep) == PUDN_PLAYER_OK && ep.port == outside_port(s) &&
         sdk_directory_seen_as(s->directory, seen) && strcmp(ep.host, seen) == 0;
}

static void found_provider(void *user, const uint8_t key[DIRECTORY_KEY_BYTES], provider_kind kind, const char *address) {
  pudn_session *s = (pudn_session *)user;
  uint32_t count = 0u;

  if (is_self(s, address)) {
    return;
  }

  sdk_object **list = sdk_object_meetings(s, &count);

  for (uint32_t i = 0u; i < count; ++i) {
    pthread_mutex_lock(&list[i]->lock);

    int match = list[i]->has_key && memcmp(list[i]->look_key, key, DIRECTORY_KEY_BYTES) == 0;

    pthread_mutex_unlock(&list[i]->lock);

    for (size_t k = 0u; match && k < sizeof(PROVIDER_PEERS) / sizeof(PROVIDER_PEERS[0]); ++k) {
      if (PROVIDER_PEERS[k].provider == kind) {
        sdk_object_add_peer(list[i], address, PROVIDER_PEERS[k].peer);
      }
    }
  }

  sdk_object_snapshot_free(list, count);
}

static void read_nodes(pudn_session *s) {
  char text[DIRECTORY_SAVED_NODES * PUDN_NET_ENDPOINT_BYTES + 1u];
  char *path = sdk_join(s->state_dir, NODES_FILE);
  int fd = path != NULL ? open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC) : -1;
  ssize_t n = fd >= 0 ? read(fd, text, sizeof(text) - 1u) : 0;

  text[n > 0 ? n : 0] = '\0';
  sdk_directory_contacts(s->directory, text, 0);

  if (fd >= 0) {
    close(fd);
  }

  free(path);
}

/* Keeps the last good list when nobody answers now */
void sdk_finder_save(pudn_session *s) {
  char nodes[DIRECTORY_SAVED_NODES][PUDN_NET_ENDPOINT_BYTES];
  uint32_t count = sdk_directory_good(s->directory, nodes, DIRECTORY_SAVED_NODES);
  pudn_buf text = { NULL, 0u, 0u, 0 };

  for (uint32_t i = 0u; i < count; ++i) {
    pudn_buf_printf(&text, "%s\n", nodes[i]);
  }

  char *path = count > 0u ? sdk_join(s->state_dir, NODES_FILE) : NULL;

  if (path != NULL && !text.failed) {
    (void)pudn_write_file_atomic(path, text.data, text.len, 0600u);
  }

  free(path);
  pudn_buf_free(&text);
}

/* A name that somebody else told could lead anywhere, and nobody judges it here; numbers were judged when they came */
static void meet_one(pudn_session *s, const char *address, int told) {
  pudn_endpoint ep;
  uint8_t ip[16];

  if (!told || (pudn_endpoint_parse(address, &ep) == PUDN_PLAYER_OK && pudn_net_ip(ep.host, ip))) {
    sdk_directory_contact(s->directory, address, 0);
  }
}

/* Anybody a link names may also know the way to others */
void sdk_finder_meet(pudn_session *s, const pudn_parsed_uri *link, int told) {
  for (uint32_t i = 0u; i < link->peer_count; ++i) {
    meet_one(s, link->peers[i], told);
  }

  for (uint32_t i = 0u; i < link->relay_count; ++i) {
    meet_one(s, link->relays[i], told);
  }
}

/* A taken UDP port only costs reach, so it does not stop the session */
int32_t sdk_finder_open(pudn_session *s, const char *entries) {
  const directory_host host = { s, next_task, found_provider };
  uint32_t count = 0u;

  if (s->no_discovery) {
    return PUDN_SDK_OK;
  }

  /* First, because the directory's thread reads it */
  int32_t rc = s->local_only || s->advertise[0] != '\0' ? PUDN_SDK_OK : sdk_router_open(s->peer_port, NULL, &s->router);

  rc = rc == PUDN_SDK_OK ? sdk_directory_open(s->peer_port, s->local_only, &host, &s->directory) : rc;

  if (rc != PUDN_SDK_OK) {
    return rc == PUDN_SDK_ERR_NET ? PUDN_SDK_OK : rc;
  }

  sdk_directory_contacts(s->directory, entries, 1);

  for (uint32_t i = 0u; i < s->own_relays; ++i) {
    sdk_directory_contact(s->directory, s->relays[i], 1);
  }

  read_nodes(s);

  sdk_object **list = sdk_object_meetings(s, &count);

  for (uint32_t i = 0u; i < count; ++i) {
    pthread_mutex_lock(&list[i]->lock);

    pudn_parsed_uri link = list[i]->link;
    int told = list[i]->told;

    pthread_mutex_unlock(&list[i]->lock);
    sdk_finder_meet(s, &link, told);
  }

  sdk_object_snapshot_free(list, count);

  return PUDN_SDK_OK;
}

void sdk_finder_close(pudn_session *s) {
  sdk_finder_save(s);
  sdk_directory_close(s->directory);
  sdk_router_close(s->router);
  s->directory = NULL;
  s->router = NULL;
}
