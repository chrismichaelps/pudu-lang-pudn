/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

const load = (name) => import(`data:text/javascript,${encodeURIComponent(readFileSync(new URL(`../../frontend/js/${name}.js`, import.meta.url), 'utf8'))}`);
const view = await load('view');
const format = await load('format');

const item = (number, more = {}) => ({
  number, name: `item ${number}`, label: '', state: 'seeding', totalBytes: 100, doneBytes: 100, uploadedBytes: 0, downloadRate: 0, uploadRate: 0, downloaded: true, turn: number, ...more,
});
const numbers = (items, some) => view.arranged(items, { ...view.FIRST_VIEW, ...some }).map((each) => each.number);

test('the newest item comes first until a person wants another order', () => {
  const items = [item(1, { name: 'b10' }), item(2, { name: 'B9' }), item(3, { name: 'a' })];
  assert.deepEqual(numbers(items), [3, 2, 1]);
  assert.deepEqual(numbers(items, { turned: true }), [1, 2, 3]);
  assert.deepEqual(numbers(items, { sort: 'name' }), [3, 2, 1]);
  assert.deepEqual(numbers(items, { sort: 'name', turned: true }), [1, 2, 3]);
});

test('items that are alike keep the newest first, whichever way they are sorted', () => {
  const items = [item(1), item(2), item(3)];
  assert.deepEqual(numbers(items, { sort: 'size' }), [3, 2, 1]);
  assert.deepEqual(numbers(items, { sort: 'size', turned: true }), [3, 2, 1]);
});

test('every state belongs to one group besides all of them', () => {
  for (const state of ['queued', 'hashing', 'resolving', 'downloading', 'verifying', 'seeding', 'partial', 'moving', 'paused', 'error']) {
    for (const downloaded of [true, false]) {
      const held = view.GROUPS.filter((group) => group.name !== 'all' && group.holds(item(1, { state, downloaded }))).length;
      assert.equal(held, 1, `${state} ${downloaded}`);
    }
  }
});

test('a search looks for every word in names and labels', () => {
  const film = item(1, { name: 'Summer Film.mp4', label: 'Holiday' });
  assert.ok(view.matches(film, 'film summer') && view.matches(film, 'HOLIDAY film') && view.matches(film, ''));
  assert.ok(!view.matches(film, 'film winter'));
  assert.deepEqual(numbers([film, item(2)], { label: 'Holiday' }), [1]);
});

test('totals add speeds, and count groups and labels', () => {
  const sum = view.totals([item(1, { label: 'a', uploadRate: 5 }), item(2, { label: 'a', state: 'downloading', downloadRate: 7 })]);
  assert.deepEqual([sum.up, sum.down, sum.counts.all, sum.counts.sharing, sum.counts.downloading, sum.labels.get('a')], [5, 7, 2, 1, 1, 2]);
});

test('a range is chosen either way, and only what is there', () => {
  assert.deepEqual(view.between(['a', 'b', 'c', 'd'], 'c', 'a'), ['a', 'b', 'c']);
  assert.deepEqual(view.between(['a', 'b'], 'gone', 'b'), ['b']);
});

test('the time for slower speeds may go past midnight', () => {
  const day = { slowByTime: true, slowFrom: 480, slowUntil: 1080 };
  const night = { slowByTime: true, slowFrom: 1320, slowUntil: 360 };
  assert.deepEqual([479, 480, 1079, 1080].map((minute) => view.isSlowTime(day, minute)), [false, true, true, false]);
  assert.deepEqual([1320, 0, 359, 360, 720].map((minute) => view.isSlowTime(night, minute)), [true, true, true, false, false]);
  assert.ok(!view.isSlowTime({ ...day, slowByTime: false }, 600) && !view.isSlowTime({ ...day, slowUntil: 480 }, 480));
  assert.equal(view.minuteOf(view.clockOf(1439)), 1439);
  assert.deepEqual(['', '25:00', 'x'].map(view.minuteOf), [0, 0, 0]);
});

test('a link says where it leads', () => {
  const lead = (text) => view.kindOfLink(text);
  assert.deepEqual(['pudn://v1/x', 'pudn://drop/v1/x', 'pudn://channel/v1/x', '/a/drop/b'].map(lead), ['item', 'person', 'channel', 'none']);
});

test('goals, copies and times are told in words', () => {
  assert.equal(format.goalText({ ratio: 150, seconds: 7200 }), 'until it was shared 1.50× or 2 hours have passed');
  assert.equal(format.goalText({ ratio: 0, seconds: 0 }), 'until you stop it');
  assert.equal(format.copiesText(100), '1 copy among others now');
  assert.match(format.copiesText(40), /^40%/);
  assert.equal(format.duration(86400 * 3), '3 days');
});
