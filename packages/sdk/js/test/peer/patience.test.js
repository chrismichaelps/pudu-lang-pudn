// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// How long sources and relays are left alone between visits.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { JoinPatience, Patience } from '../../src/peer/exchange/patience.js';
import { Mirror } from '../../src/peer/exchange/mirror.js';

const waits = (patience, count, visit = { lasted: 0 }) => Array.from({ length: count }, () => patience.next(visit));

test('a source that never gave anything is asked less and less often', () => {
  assert.deepEqual(waits(new Patience('relay'), 7), [2000, 4000, 8000, 16000, 32000, 60000, 60000]);
});

test('a relay that gave blocks lately is asked again soon, and a web server is not', () => {
  const [relay, web] = [new Patience('relay'), new Patience('web')];
  relay.gave();
  web.gave();
  assert.deepEqual(waits(relay, 4), [2000, 2000, 2000, 2000]);
  assert.deepEqual(waits(web, 4), [2000, 4000, 8000, 16000]);
});

test('meeting only oneself is tried again quickly at first, then less and less often', () => {
  const patience = new Patience('relay');
  assert.deepEqual(waits(patience, 9, { lasted: 0, isSelf: true }), [500, 1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000]);
});

test('a relay is joined again after a growing wait that differs between those who left it', () => {
  const patience = new JoinPatience();
  for (const most of [500, 1000, 2000, 4000, 5000, 5000]) {
    const wait = patience.next(0);
    assert.ok(wait > most / 2 - 1 && wait <= most, `${wait} of ${most}`);
  }
  assert.ok(patience.next(6000) <= 500);
});

test('two ends of one connection find each other, and nobody else', async () => {
  const channel = (print) => ({ fingerprint: async () => print });
  const mirror = new Mirror();
  assert.equal(await mirror.meet(channel('a'), true), false);
  assert.equal(await mirror.meet(channel('b'), true), false);
  assert.equal(await mirror.met(channel('a'), true), false);
  assert.equal(await mirror.meet(channel('a'), false), true);
  assert.equal(await mirror.met(channel('a'), true), true);
  assert.equal(await mirror.met(channel('b'), true), false);
});
