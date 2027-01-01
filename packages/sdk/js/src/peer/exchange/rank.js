// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Which sources deserve a connection, by how fast they gave blocks.

export const LOOK_MS = 2000;
export const LOOK_MOST_MS = 10000;
export const KEPT_MS = 60000;
export const STAYS_MS = 10000;
export const SWAPS = 4;
export const PLACES = 8;

const TIMES_BETTER = 2;
const LEAST_BLOCKS = 2;

/** One source as the ranking remembers it. */
export function newRank() {
  return {
    seated: false,
    leaves: false,
    blocks: 0,
    bytes: 0,
    seatedAt: 0,
    since: 0,
    judgedAt: 0,
    speed: 0,
    staysUntil: 0
  };
}

export function seat(rank, now) {
  rank.seated = true;
  rank.leaves = false;
  rank.blocks = 0;
  rank.bytes = 0;
  rank.seatedAt = now;
  rank.since = now;
  rank.staysUntil = 0;
}

export function gave(rank, bytes) {
  rank.blocks += 1;
  rank.bytes += bytes;
}

function isKnown(rank, now) {
  return rank.judgedAt !== 0 && now - rank.judgedAt < KEPT_MS;
}

function isJudgedHere(rank) {
  return rank.judgedAt > rank.seatedAt;
}

function judge(rank, now) {
  const took = now - rank.since;
  if (took < LOOK_MS || (rank.blocks < LEAST_BLOCKS && took < LOOK_MOST_MS)) return;
  const speed = Math.floor(rank.bytes * 1000 / took);
  rank.speed = isJudgedHere(rank) ? Math.floor((rank.speed + speed) / 2) : speed;
  rank.judgedAt = now;
  rank.since = now;
  rank.blocks = 0;
  rank.bytes = 0;
}

export function leave(rank, now) {
  if (rank.seated) judge(rank, now);
  rank.seated = false;
  rank.leaves = false;
}

export function stay(rank, now) {
  rank.leaves = false;
  rank.staysUntil = now + STAYS_MS;
}

function hope(all, now) {
  let sum = 0;
  let known = 0;
  for (const one of all) {
    if (isKnown(one.rank, now)) {
      sum += one.rank.speed;
      known += 1;
    }
  }
  return known > 0 ? Math.floor(sum / known) * TIMES_BETTER + 1 : 1;
}

function valueOf(one, unknown, now) {
  return isKnown(one.rank, now) ? one.rank.speed : one.failed ? 0 : unknown;
}

function bestWaiting(all, now, skip) {
  const unknown = hope(all, now);
  let last = { at: all.length, value: Number.POSITIVE_INFINITY };
  for (let round = 0; round <= skip; round++) {
    let best = { at: all.length, value: 0 };
    for (let i = 0; i < all.length; i++) {
      const value = valueOf(all[i], unknown, now);
      const left = value < last.value || (value === last.value && last.at < all.length && i > last.at);
      if (all[i].waits && left && (best.at === all.length || value > best.value)) best = { at: i, value };
    }
    if (best.at === all.length) return best;
    last = best;
  }
  return last;
}

/** The one that waits and deserves a place most, or all.length when none waits. */
export function next(all, now) {
  return bestWaiting(all, now, 0).at;
}

function slowestSeated(all, now) {
  let slowest = all.length;
  for (let i = 0; i < all.length; i++) {
    const rank = all[i].rank;
    if (rank.seated && !rank.leaves && isJudgedHere(rank) && now >= rank.staysUntil &&
        (slowest === all.length || rank.speed < all[slowest].rank.speed)) {
      slowest = i;
    }
  }
  return slowest;
}

function deservesPlace(waiting, seated, now) {
  if (isKnown(waiting.rank, now)) return waiting.rank.speed > seated.speed * TIMES_BETTER;
  return !waiting.failed;
}

/** Judges those that are seated and, once all places are taken, asks the slowest to leave. */
export function swap(all, places, now) {
  let seated = 0;
  let leaving = 0;
  let unproven = 0;
  for (const one of all) {
    if (!one.rank.seated) continue;
    judge(one.rank, now);
    seated += 1;
    leaving += one.rank.leaves ? 1 : 0;
    unproven += !one.rank.leaves && !isJudgedHere(one.rank) && one.rank.blocks === 0 ? 1 : 0;
  }
  let asked = 0;
  while (seated >= places && leaving + unproven < SWAPS) {
    const worst = slowestSeated(all, now);
    const best = bestWaiting(all, now, leaving);
    if (worst === all.length || best.at === all.length || !deservesPlace(all[best.at], all[worst].rank, now)) break;
    all[worst].rank.leaves = true;
    leaving += 1;
    asked += 1;
  }
  return asked;
}
