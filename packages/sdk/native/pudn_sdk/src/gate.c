/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_gate - who may stay when more callers come than there are places
 */
#include "gate.h"

#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>

/* Workers that were told to go need a moment; no more than this many at once */
#define LEAVING_MOST 64u

void sdk_gate_init(sdk_gate *g) {
  memset(g, 0, sizeof(*g));
  pthread_mutex_init(&g->lock, NULL);
}

void sdk_gate_destroy(sdk_gate *g) { pthread_mutex_destroy(&g->lock); }

/* An address of the newer sort counts by its network, as one customer has all of it */
void sdk_gate_address(int fd, uint8_t address[16]) {
  struct sockaddr_storage from;
  socklen_t len = sizeof(from);

  memset(address, 0, 16u);

  if (fd < 0 || getpeername(fd, (struct sockaddr *)&from, &len) != 0) {
    return;
  }

  if (from.ss_family == AF_INET) {
    address[0] = 4u;
    memcpy(address + 1, &((const struct sockaddr_in *)&from)->sin_addr, 4u);
  } else if (from.ss_family == AF_INET6) {
    const uint8_t *bytes = ((const struct sockaddr_in6 *)&from)->sin6_addr.s6_addr;
    int old = IN6_IS_ADDR_V4MAPPED(&((const struct sockaddr_in6 *)&from)->sin6_addr);

    address[0] = old ? 4u : 6u;
    memcpy(address + 1, old ? bytes + 12 : bytes, old ? 4u : 8u);
  }
}

static uint32_t unproven_from(const sdk_gate *g, const uint8_t address[16]) {
  uint32_t count = 0u;

  for (uint32_t i = 0u; i < SDK_MAX_INBOUND; ++i) {
    count += g->places[i].taken && g->places[i].asked_at == 0u && memcmp(g->places[i].address, address, 16u) == 0;
  }

  return count;
}

/* The place to give away, or SDK_MAX_INBOUND */
static uint32_t choose(const sdk_gate *g, uint64_t now) {
  uint32_t best = SDK_MAX_INBOUND;
  uint32_t most = 0u;

  for (uint32_t i = 0u; i < SDK_MAX_INBOUND; ++i) {
    const sdk_place *p = &g->places[i];

    if (p->asked_at != 0u || p->fd < 0) {
      continue;
    }

    uint32_t count = unproven_from(g, p->address);

    if (count > most || (count == most && p->came_at < g->places[best].came_at)) {
      most = count;
      best = i;
    }
  }

  for (uint32_t i = 0u; most == 0u && i < SDK_MAX_INBOUND; ++i) {
    const sdk_place *p = &g->places[i];

    if (p->fd >= 0 && now - p->asked_at >= SDK_GATE_IDLE_MS && (best == SDK_MAX_INBOUND || p->asked_at < g->places[best].asked_at)) {
      best = i;
    }
  }

  return best;
}

sdk_pass sdk_gate_enter(sdk_gate *g, int fd, const uint8_t address[16], uint64_t now) {
  uint32_t i = 0u;
  sdk_pass pass = 0u;

  pthread_mutex_lock(&g->lock);

  while (i < SDK_MAX_INBOUND && g->places[i].taken) {
    ++i;
  }

  if (i == SDK_MAX_INBOUND && g->leaving < LEAVING_MOST && (i = choose(g, now)) < SDK_MAX_INBOUND) {
    /* Its worker wakes up, finds the line dead and closes it */
    (void)shutdown(g->places[i].fd, SHUT_RDWR);
    g->leaving++;
  }

  if (i < SDK_MAX_INBOUND) {
    g->places[i] = (sdk_place){ .came_at = now, .fd = fd, .taken = 1 };
    memcpy(g->places[i].address, address, 16u);
    pass = (uint64_t)++g->numbers[i] << 32 | (i + 1u);
  }

  pthread_mutex_unlock(&g->lock);

  return pass;
}

static sdk_place *place_of(sdk_gate *g, sdk_pass pass) {
  uint32_t i = (uint32_t)pass - 1u;

  return pass != 0u && i < SDK_MAX_INBOUND && g->numbers[i] == (uint32_t)(pass >> 32) ? &g->places[i] : NULL;
}

int sdk_gate_line(sdk_gate *g, sdk_pass pass, int fd) {
  pthread_mutex_lock(&g->lock);

  sdk_place *p = place_of(g, pass);

  if (p != NULL) {
    p->fd = fd;
  }

  pthread_mutex_unlock(&g->lock);

  return p != NULL;
}

void sdk_gate_asked(sdk_gate *g, sdk_pass pass, uint64_t now) {
  pthread_mutex_lock(&g->lock);

  sdk_place *p = place_of(g, pass);

  if (p != NULL) {
    p->asked_at = now > 0u ? now : 1u;
  }

  pthread_mutex_unlock(&g->lock);
}

void sdk_gate_leave(sdk_gate *g, sdk_pass pass) {
  pthread_mutex_lock(&g->lock);

  sdk_place *p = place_of(g, pass);

  if (p != NULL) {
    *p = (sdk_place){ .fd = -1 };
  } else if (pass != 0u && g->leaving > 0u) {
    g->leaving--;
  }

  pthread_mutex_unlock(&g->lock);
}
