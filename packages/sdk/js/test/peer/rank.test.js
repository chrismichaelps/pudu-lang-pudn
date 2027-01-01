// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Which sources deserve a connection.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { gave, KEPT_MS, leave, LOOK_MS, newRank, next, seat, stay, swap, SWAPS } from '../../src/peer/exchange/rank.js';
import { Schedule } from '../../src/peer/exchange/schedule.js';

function seatAll(all, places, now) {
  let seated = all.reduce((sum, one) => sum + (one.rank.seated ? 1 : 0), 0);
  while (seated < places) {
    const at = next(all, now);
    if (at === all.length) break;
    seat(all[at].rank, now);
    all[at].waits = false;
    seated += 1;
  }
  return seated;
}

function unseatAsked(all, now) {
  for (const one of all) {
    if (!one.rank.leaves) continue;
    leave(one.rank, now);
    one.waits = true;
  }
}

test('twenty slow sources come before two fast ones, and only eight have a place at a time', () => {
  const sources = 22;
  const places = 8;
  const slow = 20;
  const ranks = Array.from({ length: sources }, () => newRank());
  const all = ranks.map((rank) => ({ rank, waits: true, failed: false }));
  let now = 1000;

  assert.equal(seatAll(all, places, now), places);
  assert.equal(ranks[0].seated && ranks[places - 1].seated && !ranks[places].seated, true);
  assert.equal(swap(all, places, now + 100), 0);

  for (let second = 0; second < 20; second++) {
    now += 1000;
    for (let i = 0; i < sources; i++) {
      for (let k = 0; ranks[i].seated && k < (i < slow ? 1 : 40); k++) gave(ranks[i], 65536);
    }
    assert.ok(swap(all, places, now) <= SWAPS);
    unseatAsked(all, now);
    assert.equal(seatAll(all, places, now), places);
  }

  assert.equal(ranks[slow].seated && ranks[slow + 1].seated, true);
  assert.equal(swap(all, places, now), 0);

  now += KEPT_MS;
  let slowSeated = 0;
  while (!ranks[slowSeated].seated) slowSeated += 1;
  gave(ranks[slow], 50000000);
  gave(ranks[slow + 1], 50000000);
  assert.equal(swap(all, places, now), SWAPS);
  assert.equal(!ranks[slow].leaves && !ranks[slow + 1].leaves, true);

  let asked = 0;
  while (!ranks[asked].leaves) asked += 1;
  stay(ranks[asked], now);
  swap(all, places, now + 1);
  assert.equal(!ranks[asked].leaves && ranks[asked].seated, true);
});

test('a slower source that left lowers what is expected of the untried ones, which still get their turn', () => {
  const ranks = [newRank(), newRank(), newRank()];
  const all = ranks.map((rank, i) => ({ rank, waits: i !== 1, failed: false }));
  for (let i = 0; i < 2; i++) {
    seat(ranks[i], 1000);
    gave(ranks[i], 30000 + i * 10000);
    gave(ranks[i], 30000 + i * 10000);
  }
  leave(ranks[0], 1000 + LOOK_MS);
  all[0].waits = true;
  assert.equal(next(all, 1000 + LOOK_MS), 2);
  assert.equal(swap(all, 1, 1000 + LOOK_MS), 1);
  assert.equal(ranks[1].leaves, true);
});

test('addresses where nobody answers never hold more than a few places while others work', () => {
  const sources = 40;
  const places = 8;
  const ranks = Array.from({ length: sources }, () => newRank());
  const all = ranks.map((rank) => ({ rank, waits: true, failed: false }));
  let now = 1000;
  seatAll(all, places, now);

  for (let second = 0; second < 120; second++) {
    let working = 0;
    now += 1000;
    for (let i = 0; i < sources; i++) {
      if (ranks[i].seated && i < places) {
        gave(ranks[i], 65536);
        working += 1;
      } else if (ranks[i].seated && now - ranks[i].seatedAt >= 5000) {
        leave(ranks[i], now);
        all[i].waits = true;
        all[i].failed = true;
      }
    }
    assert.ok(working >= places - SWAPS);
    swap(all, places, now);
    unseatAsked(all, now);
    seatAll(all, places, now);
  }

  for (let i = 0; i < places; i++) assert.equal(ranks[i].seated, true);
});

test('a source that alone holds a missing block is known to the schedule', () => {
  const held = { has: (index) => index === 0, size: 1 };
  const schedule = new Schedule(3, held);
  const only = (index) => index === 1;
  const both = () => true;
  schedule.meet('a', only);
  assert.equal(schedule.alone(only), true);
  schedule.meet('b', both);
  assert.equal(schedule.alone(only), false);
  assert.equal(schedule.alone(() => false), false);
});
