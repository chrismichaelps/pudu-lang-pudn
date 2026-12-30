/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Goes to the places of others. Every way to a place is tried on its own, a few
 * at once, and the first that leads there does the talking. Nobody there means
 * trying again later, up to the day the drop ends.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "drop.h"

#define DIALS_AT_ONCE 32u
#define DIALS_FOR_ONE 4u
#define RETRY_MS 1000u
#define RETRY_CODE_MS 8000u         /* Somebody is looking at a screen */
#define RETRY_CONTACT_MS 60000u
#define SHIFT_MOST 6u

typedef struct {
  sdk_drop *drop;
  uint32_t slot;
} errand;

/* The next way that is due, now ours to try */
static int claim_way(sdk_object *place, uint64_t now, uint32_t *slot) {
  int found = 0;
  pthread_mutex_lock(&place->lock);
  for (uint32_t i = 0u; i < place->peer_count && !found; ++i) {
    sdk_peer *p = &place->peers[i];
    if (!p->active && !p->banned && p->kind != PEER_WEB && p->retry_at <= now) {
      p->active = 1;
      *slot = i;
      found = 1;
    }
  }
  pthread_mutex_unlock(&place->lock);
  return found;
}

static void finish_way(const sdk_drop *d, uint32_t slot, int reached) {
  sdk_object *place = d->place;
  uint64_t most = d->contact[0] != '\0' ? RETRY_CONTACT_MS : RETRY_CODE_MS;
  pthread_mutex_lock(&place->lock);
  sdk_peer *p = &place->peers[slot];
  p->active = 0;
  p->failures = reached ? 0u : p->failures + 1u;
  uint64_t wait = (uint64_t)RETRY_MS << (p->failures < SHIFT_MOST ? p->failures : SHIFT_MOST);
  p->retry_at = sdk_now_ms() + (wait < most ? wait : most);
  pthread_mutex_unlock(&place->lock);
}

/* One conversation at a time, however many ways lead there */
static int claim_talk(sdk_drop *d) {
  pthread_mutex_lock(&d->session->drops->lock);
  int ours = drop_is_live(d) && !d->talking;
  d->talking = d->talking || ours;
  pthread_mutex_unlock(&d->session->drops->lock);
  return ours;
}

static void *errand_main(void *arg) {
  errand job = *(errand *)arg;
  sdk_drop *d = job.drop;
  pudn_session *s = d->session;
  pudn_secure_conn conn;
  free(arg);
  pthread_mutex_lock(&d->place->lock);
  sdk_peer peer = d->place->peers[job.slot];
  pthread_mutex_unlock(&d->place->lock);
  int reached = sdk_peer_dial(d->place, &peer, &conn) == PUDN_SDK_OK;
  if (reached) {
    if (claim_talk(d)) {
      (void)sdk_talk_call(d, &conn, peer.kind == PEER_RELAY);
      pthread_mutex_lock(&s->drops->lock);
      d->talking = 0;
      pthread_mutex_unlock(&s->drops->lock);
    }
    close(conn.fd);
  }
  finish_way(d, job.slot, reached);
  pthread_mutex_lock(&s->drops->lock);
  d->dials--;
  s->drops->dials--;
  pthread_mutex_unlock(&s->drops->lock);
  drop_release(d);
  sdk_session_thread_done(s);
  return NULL;
}

/* Called now and then by one thread */
void sdk_courier_tick(pudn_session *s, uint64_t now) {
  sdk_drops *all = s->drops;
  for (;;) {
    errand *job = NULL;
    uint32_t slot = 0u;
    pthread_mutex_lock(&all->lock);
    sdk_drop *d = all->dials < DIALS_AT_ONCE ? all->list : NULL;
    while (d != NULL && (d->hosts || !drop_is_live(d) || d->talking || d->dials >= DIALS_FOR_ONE || !claim_way(d->place, now, &slot))) {
      d = d->next;
    }
    if (d != NULL) {
      d->refs++;
      d->dials++;
      all->dials++;
    }
    pthread_mutex_unlock(&all->lock);
    if (d == NULL) {
      return;
    }
    job = (errand *)calloc(1u, sizeof(*job));
    if (job != NULL) {
      *job = (errand){ d, slot };
    }
    if (job == NULL || !sdk_session_spawn(s, errand_main, job)) {
      free(job);
      finish_way(d, slot, 0);
      pthread_mutex_lock(&all->lock);
      d->dials--;
      all->dials--;
      pthread_mutex_unlock(&all->lock);
      drop_release(d);
      return;
    }
  }
}
