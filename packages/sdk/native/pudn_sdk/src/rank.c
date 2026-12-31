/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Which sources deserve a connection. See rank.h.
 */
#include "rank.h"

#define TIMES_BETTER 2u             /* A known source has to be so many times as fast to replace another */
#define LEAST_BLOCKS 2u             /* One block says little about a speed */

void sdk_rank_seat(sdk_rank *r, uint64_t now) {
  r->seated = 1;
  r->leaves = 0;
  r->blocks = 0u;
  r->bytes = 0u;
  r->seated_at = now;
  r->since = now;
  r->stays_until = 0u;
}

void sdk_rank_gave(sdk_rank *r, size_t bytes) {
  r->blocks++;
  r->bytes += bytes;
}

static int is_known(const sdk_rank *r, uint64_t now) {
  return r->judged_at != 0u && now - r->judged_at < SDK_RANK_KEPT_MS;
}

static int is_judged_here(const sdk_rank *r) {
  return r->judged_at > r->seated_at;
}

static void judge(sdk_rank *r, uint64_t now) {
  uint64_t took = now - r->since;

  if (took < SDK_RANK_LOOK_MS || (r->blocks < LEAST_BLOCKS && took < SDK_RANK_LOOK_MOST_MS)) {
    return;
  }

  uint64_t speed = r->bytes * 1000u / took;

  r->speed = is_judged_here(r) ? (r->speed + speed) / 2u : speed;
  r->judged_at = now;
  r->since = now;
  r->blocks = 0u;
  r->bytes = 0u;
}

void sdk_rank_leave(sdk_rank *r, uint64_t now) {
  if (r->seated) {
    judge(r, now);
  }

  r->seated = 0;
  r->leaves = 0;
}

void sdk_rank_stay(sdk_rank *r, uint64_t now) {
  r->leaves = 0;
  r->stays_until = now + SDK_RANK_STAYS_MS;
}

/* What is expected of a source nobody knows: enough to be tried before all but the fast ones */
static uint64_t hope(const sdk_candidate *all, uint32_t count, uint64_t now) {
  uint64_t sum = 0u;
  uint32_t known = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    if (is_known(all[i].rank, now)) {
      sum += all[i].rank->speed;
      ++known;
    }
  }

  return known > 0u ? sum / known * TIMES_BETTER + 1u : 1u;
}

typedef struct {
  uint32_t at;                      /* The count of candidates for none */
  uint64_t value;                   /* Its speed, or what is expected of it */
} choice;

static uint64_t value_of(const sdk_candidate *c, uint64_t unknown, uint64_t now) {
  return is_known(c->rank, now) ? c->rank->speed : c->failed ? 0u : unknown;
}

/* Skips the first ones: skip 0 is the best that waits, 1 the next, and so on */
static choice best_waiting(const sdk_candidate *all, uint32_t count, uint64_t now, uint32_t skip) {
  uint64_t unknown = hope(all, count, now);
  choice last = { count, UINT64_MAX };

  for (uint32_t round = 0u; round <= skip; ++round) {
    choice best = { count, 0u };

    for (uint32_t i = 0u; i < count; ++i) {
      uint64_t value = value_of(&all[i], unknown, now);
      int is_left = value < last.value || (value == last.value && last.at < count && i > last.at);

      if (all[i].waits && is_left && (best.at == count || value > best.value)) {
        best = (choice) { i, value };
      }
    }

    if (best.at == count) {
      return best;
    }

    last = best;
  }

  return last;
}

uint32_t sdk_rank_next(const sdk_candidate *all, uint32_t count, uint64_t now) {
  return best_waiting(all, count, now, 0u).at;
}

static uint32_t slowest_seated(const sdk_candidate *all, uint32_t count, uint64_t now) {
  uint32_t slowest = count;

  for (uint32_t i = 0u; i < count; ++i) {
    const sdk_rank *r = all[i].rank;

    if (r->seated && !r->leaves && is_judged_here(r) && now >= r->stays_until && (slowest == count || r->speed < all[slowest].rank->speed)) {
      slowest = i;
    }
  }

  return slowest;
}

/* An untried source may replace any other, a known one only a much slower one */
static int deserves_place(const sdk_candidate *waiting, const sdk_rank *seated, uint64_t now) {
  if (is_known(waiting->rank, now)) {
    return waiting->rank->speed > seated->speed * TIMES_BETTER;
  }

  return !waiting->failed;
}

uint32_t sdk_rank_swap(const sdk_candidate *all, uint32_t count, uint32_t places, uint64_t now) {
  uint32_t seated = 0u;
  uint32_t leaving = 0u;
  uint32_t unproven = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    sdk_rank *r = all[i].rank;

    if (r->seated) {
      judge(r, now);
      ++seated;
      leaving += r->leaves != 0;
      unproven += !r->leaves && !is_judged_here(r) && r->blocks == 0u;
    }
  }

  uint32_t asked = 0u;

  while (seated >= places && leaving + unproven < SDK_RANK_SWAPS) {
    uint32_t worst = slowest_seated(all, count, now);
    choice best = best_waiting(all, count, now, leaving); /* Those before it are for the places already given up */

    if (worst == count || best.at == count || !deserves_place(&all[best.at], all[worst].rank, now)) {
      break;
    }

    all[worst].rank->leaves = 1;
    ++leaving;
    ++asked;
  }

  return asked;
}
