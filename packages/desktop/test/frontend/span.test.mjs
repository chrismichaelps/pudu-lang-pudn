/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

const { span } = await import(`data:text/javascript,${encodeURIComponent(readFileSync(new URL('../../frontend/js/span.js', import.meta.url), 'utf8'))}`);

const base = { count: 10000, columns: 1, height: 136, gap: 10, extras: new Map(), top: 0, view: 800, over: 600 };
const whole = ({ from, to, before, after }, { columns, height, gap, extras }) => {
  let sum = before + after;
  for (let line = from / columns; line < Math.ceil(to / columns); line += 1) sum += height + gap + (extras.get(line) ?? 0);
  return sum;
};

test('a short list is all there', () => {
  assert.deepEqual(span({ ...base, count: 3 }), { from: 0, to: 3, before: 0, after: 0 });
  assert.deepEqual(span({ ...base, count: 0 }), { from: 0, to: 0, before: 0, after: 0 });
});

test('few of many rows are near, and the others keep their room', () => {
  for (const columns of [1, 2]) {
    for (const top of [0, 5000, 700000, 1459000]) {
      const given = { ...base, columns, top: Math.min(top, (10000 / columns) * 146 - 800), extras: new Map([[2, 900], [4000, 300]]) };
      const near = span(given);
      assert.ok(near.to - near.from <= columns * 18, `${near.to - near.from} rows`);
      assert.ok(near.before <= given.top && near.from % columns === 0);
      assert.equal(whole(near, given), (10000 / columns) * 146 + 1200);
    }
  }
});

test('the last rows stay when the list became shorter than where it was scrolled to', () => {
  const near = span({ ...base, count: 5, columns: 2, top: 90000 });
  assert.deepEqual([near.from, near.to, near.after], [4, 5, 0]);
});

test('a row taller than the window stays while any of it can be seen', () => {
  const near = span({ ...base, extras: new Map([[1, 20000]]), top: 10000 });
  assert.equal(near.from, 1);
  assert.equal(near.to, 2);
});
