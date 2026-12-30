/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Lines and the queue of events.
 *
 * A packet that is lost costs a reliable line time and bytes, because it is sent
 * again. Impairment of whole messages is something else: it stands for software
 * or somebody between the two, and nothing repairs it.
 */
#include "world.h"

#define PACKET_HEAD 40u
#define RESEND_ROUNDS 12u
#define RESEND_LEAST 10000u
#define PACKETS_DRAWN 4096u /* Longer messages scale the outcome of this many */

/* 1 when this packet is lost */
static int packet_lost(const lab_link *link, line_state *state, lab_random *random) {
  state->packets++;

  if (link->drop_every > 0u && state->packets % link->drop_every == 0u) {
    return 1;
  }

  if (link->burst_loss > 0.0) {
    double leave = 1.0 / link->burst_length;
    double enter = link->burst_loss >= 1.0 ? 1.0 : leave * link->burst_loss / (1.0 - link->burst_loss);

    if (!state->used) {
      state->used = 1u;
      state->bursting = (uint8_t)lab_random_chance(random, link->burst_loss);

      return state->bursting ? 1 : lab_random_chance(random, link->loss);
    }

    state->bursting = state->bursting ? !lab_random_chance(random, link->burst_loss >= 1.0 ? 0.0 : leave) : lab_random_chance(random, enter);

    if (state->bursting) {
      return 1;
    }
  }

  return lab_random_chance(random, link->loss);
}

transit line_send(const lab_link *link, line_state *state, uint64_t now, uint64_t bytes, uint64_t *sender_free, uint64_t sender_rate, int reliable,
                  lab_random *random, line_counts *counts) {
  transit t = { 0u, 0u, 0u, 0u, 0u, 0u };
  uint64_t packets = (bytes + link->mtu - 1u) / link->mtu;
  uint64_t whole = bytes + packets * PACKET_HEAD;
  uint64_t round_trip = 2u * link->latency + link->ack_delay;
  uint64_t begins = now > state->free_at ? now : state->free_at;
  uint64_t recovery = 0u;

  counts->messages++;

  if (link->down) {
    t.lost = 1u;
    t.broken = 1u;
    counts->messages_lost++;

    return t;
  }

  begins = begins > *sender_free ? begins : *sender_free;

  uint64_t waiting = link->bandwidth > 0u ? (begins - now) * link->bandwidth / LAB_SECOND : 0u;

  counts->queue_most = waiting > counts->queue_most ? waiting : counts->queue_most;

  if (link->queue > 0u && waiting + whole > link->queue && waiting > 0u) {
    if (link->queue_drops && !reliable) {
      counts->packets_dropped += packets;
      counts->messages_lost++;
      t.lost = 1u;

      return t;
    }

    /* A reliable sender notices the loss and sends again after a while */
    recovery += link->queue_drops ? round_trip + RESEND_LEAST : 0u;
    counts->packets_dropped += link->queue_drops ? 1u : 0u;
  }

  uint64_t carried = whole;
  uint64_t left = packets;
  int can_lose = link->loss > 0.0 || link->burst_loss > 0.0 || link->drop_every > 0u;

  for (uint32_t round = 0u; can_lose && left > 0u; ++round) {
    uint64_t drawn = left < PACKETS_DRAWN ? left : PACKETS_DRAWN;
    uint64_t lost = 0u;

    for (uint64_t i = 0u; i < drawn; ++i) {
      lost += (uint64_t)packet_lost(link, state, random);
    }

    lost = (lost * left + drawn / 2u) / drawn;
    counts->packets_dropped += lost;

    if (lost > 0u && (!reliable || round == RESEND_ROUNDS)) {
      t.lost = 1u;
      t.broken = reliable != 0;
      break;
    }

    if (lost > 0u) {
      uint64_t wait = round_trip > RESEND_LEAST ? round_trip : RESEND_LEAST;

      recovery += wait << (round < 6u ? round : 6u);
      carried += lost * (link->mtu + PACKET_HEAD);
      counts->packets_resent += lost;
    }

    left = lost;
  }

  uint64_t on_line = link->bandwidth > 0u ? carried * LAB_SECOND / link->bandwidth : 0u;
  uint64_t on_sender = sender_rate > 0u ? carried * LAB_SECOND / sender_rate : 0u;

  state->free_at = begins + on_line;
  *sender_free = sender_rate > 0u ? begins + on_sender : *sender_free;
  counts->bytes_sent += carried;
  t.arrives = begins + (on_line > on_sender ? on_line : on_sender) + link->latency + lab_random_span(random, link->jitter) + recovery;
  t.lost |= (uint8_t)lab_random_chance(random, link->message_loss);
  t.broken |= (uint8_t)(reliable && lab_random_chance(random, link->cut));
  t.damaged = (uint8_t)(lab_random_chance(random, link->corrupt) || lab_random_chance(random, link->truncate));
  t.twice = (uint8_t)lab_random_chance(random, link->duplicate);
  t.late = (uint8_t)lab_random_chance(random, link->reorder);

  if (t.late) {
    t.arrives += round_trip + RESEND_LEAST;
    counts->messages_reordered++;
  } else {
    if (reliable && t.arrives < state->last_at) {
      t.arrives = state->last_at;
    }

    state->last_at = t.arrives;
  }

  counts->messages_lost += t.lost;
  counts->messages_damaged += t.damaged;
  counts->messages_twice += t.twice;

  if (!t.lost && !t.broken) {
    counts->arrived++;
    counts->bytes_received += bytes;
    counts->delay_total += t.arrives - now;
  }

  return t;
}

static int before(const sim_event *a, const sim_event *b) { return a->at < b->at || (a->at == b->at && a->order < b->order); }

void queue_push(event_queue *q, sim_event event) {
  if (q->count == q->cap) {
    q->cap = q->cap > 0u ? q->cap * 2u : 1024u;
    q->events = (sim_event *)lab_grow(q->events, q->cap, sizeof(sim_event));
  }

  event.order = q->next_order++;

  size_t at = q->count++;

  while (at > 0u) {
    size_t up = (at - 1u) / 4u;

    if (!before(&event, &q->events[up])) {
      break;
    }

    q->events[at] = q->events[up];
    at = up;
  }

  q->events[at] = event;
}

int queue_pop(event_queue *q, sim_event *event) {
  if (q->count == 0u) {
    return 0;
  }

  *event = q->events[0];

  sim_event last = q->events[--q->count];
  size_t at = 0u;

  for (;;) {
    size_t least = 4u * at + 1u;

    if (least >= q->count) {
      break;
    }

    for (size_t i = least + 1u; i < 4u * at + 5u && i < q->count; ++i) {
      least = before(&q->events[i], &q->events[least]) ? i : least;
    }

    if (!before(&q->events[least], &last)) {
      break;
    }

    q->events[at] = q->events[least];
    at = least;
  }

  q->events[at] = last;

  return 1;
}
