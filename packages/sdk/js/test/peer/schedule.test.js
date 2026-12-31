// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Choice } from '../../src/peer/exchange/choice.js';
import { Schedule } from '../../src/peer/exchange/schedule.js';

const holding = (...indexes) => (index) => indexes.includes(index);
const all = () => true;

test('the rarest block is asked for first, and a reader comes before that', () => {
  const held = new Set([5]);
  const schedule = new Schedule(6, held, () => 0);
  schedule.meet('a', all);
  schedule.meet('b', holding(0, 1, 2, 5));
  assert.equal(schedule.next('a', all), -1, 'nothing is wanted yet');
  schedule.wantAll();
  schedule.want(1);
  assert.equal(schedule.next('a', all, 0), 1);
  assert.deepEqual([schedule.next('a', all, 0), schedule.next('a', all, 0)].sort(), [3, 4]);
  assert.ok([0, 2].includes(schedule.next('a', all, 0)));
});

test('a block comes back when its source failed, and not when it is here', () => {
  const held = new Set();
  const schedule = new Schedule(2, held, () => 0);
  schedule.meet('a', all);
  schedule.wantAll();
  const first = schedule.next('a', all, 0);
  const second = schedule.next('a', all, 0);
  assert.equal(schedule.next('a', all, 0), -1);
  held.add(first);
  schedule.release(first, 'a');
  schedule.release(second, 'a');
  assert.equal(schedule.next('a', all, 0), second);
  assert.equal(schedule.next('a', all, 0), -1);
});

test('a late block is asked of one more source, never of a third', () => {
  const schedule = new Schedule(1, new Set(), () => 0);
  schedule.wantAll();
  for (const source of ['a', 'b', 'c']) schedule.meet(source, all);
  assert.equal(schedule.next('a', all, 0), 0);
  assert.equal(schedule.next('b', all, 100), -1);
  assert.equal(schedule.next('b', all, 6000), 0);
  assert.equal(schedule.next('c', all, 60000), -1);
});

test('counts follow sources that come, learn more, and leave', () => {
  const choice = new Choice(4);
  let seed = 7;
  const chance = () => (seed = (seed * 48271) % 2147483647) / 2147483647;
  const maps = new Map();
  for (let turn = 0; turn < 400; turn++) {
    const source = Math.floor(chance() * 5);
    if (chance() < 0.3) {
      maps.delete(source);
      choice.forgets(source);
    } else {
      const map = [0, 1, 2, 3].filter(() => chance() < 0.5);
      maps.set(source, map);
      choice.counts(source, (index) => map.includes(index));
    }
    const blocked = Math.floor(chance() * 4);
    choice.take(blocked);
    const counts = [0, 1, 2, 3].map((index) => [...maps.values()].filter((map) => map.includes(index)).length);
    assert.deepEqual([0, 1, 2, 3].map((index) => choice.holders(index)), counts);
    const picked = choice.rarest(all, chance());
    assert.notEqual(picked, blocked);
    assert.equal(counts[picked], Math.min(...counts.filter((_, index) => index !== blocked)));
    choice.put(blocked);
  }
});
