// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A model of a line: how many questions stay open, and what that costs.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Window } from '../../src/peer/exchange/window.js';

const BLOCK = 65536;

/** The speed once settled. Blocks leave one after another at `rate` bytes per millisecond and arrive after `delay`. */
function settle(rate, delay, rounds = 4000) {
  const window = new Window(BLOCK, 0);
  const open = [];
  let now = 0;
  let free = 0;
  let half = 0;
  for (let i = 0; i < rounds; i += 1) {
    while (open.length < window.size) {
      free = Math.max(free, now + delay / 2) + BLOCK / rate;
      open.push({ asked: now, at: free + delay / 2 });
    }
    const { asked, at } = open.shift();
    now = at;
    if (i === rounds / 2 - 1) half = now;
    window.answered(BLOCK, now - asked, now);
  }
  return { size: window.size, speed: rounds / 2 * BLOCK / (now - half) };
}

test('a line stays full at every distance', () => {
  for (const delay of [1, 50, 150, 300, 1000]) {
    const rate = 12500; /* 100 megabits a second */
    const { size, speed } = settle(rate, delay);
    assert.ok(speed > 0.95 * Math.min(rate, 256 * BLOCK / delay), `${delay} ms: ${speed} with ${size}`);
  }
});

test('a slow line gets no long queue', () => {
  assert.equal(settle(125, 50).size, 4);
  assert.ok(settle(12500, 20).size < 16);
});
