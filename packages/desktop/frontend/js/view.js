/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Which items the library shows, and in what order. No page, no calls: every function here is pure. */

const ARRIVING = new Set(['queued', 'resolving', 'downloading']);
const HERE = new Set(['seeding', 'partial']);
const isWhole = (item) => item.totalBytes > 0 && item.doneBytes >= item.totalBytes;

/* Work on files that are here counts as sharing, and on files that are not as downloading */
const isBusy = (item) => ['hashing', 'verifying', 'moving'].includes(item.state);
export const GROUPS = [
  { name: 'all', label: 'All', holds: () => true },
  { name: 'downloading', label: 'Downloading', holds: (item) => ARRIVING.has(item.state) || (isBusy(item) && item.downloaded && !isWhole(item)) },
  { name: 'sharing', label: 'Sharing', holds: (item) => HERE.has(item.state) || (isBusy(item) && (!item.downloaded || isWhole(item))) },
  { name: 'paused', label: 'Paused', holds: (item) => item.state === 'paused' },
  { name: 'trouble', label: 'Problems', holds: (item) => item.state === 'error' },
];

export const ratioOf = (item) => {
  const size = item.downloaded ? item.doneBytes : item.totalBytes;
  return size > 0 ? item.uploadedBytes / size : 0;
};

/* `down` tells which end comes first until a person turns it round */
export const SORTS = [
  { name: 'added', label: 'Date added', down: true, value: (item) => item.number },
  { name: 'name', label: 'Name', down: false, value: (item) => item.name.toLocaleLowerCase() },
  { name: 'size', label: 'Size', down: true, value: (item) => item.totalBytes },
  { name: 'progress', label: 'Progress', down: false, value: (item) => (item.totalBytes > 0 ? item.doneBytes / item.totalBytes : 0) },
  { name: 'speed', label: 'Speed', down: true, value: (item) => item.downloadRate + item.uploadRate },
  { name: 'ratio', label: 'Shared', down: true, value: ratioOf },
  { name: 'turn', label: 'Download order', down: false, value: (item) => item.turn },
];

export const FIRST_VIEW = { group: 'all', label: '', words: '', sort: 'added', turned: false };

const groupOf = (name) => GROUPS.find((group) => group.name === name) ?? GROUPS[0];
const sortOf = (name) => SORTS.find((sort) => sort.name === name) ?? SORTS[0];
const compare = (a, b) => (typeof a === 'string' ? a.localeCompare(b, undefined, { numeric: true }) : a - b);

/* Every word has to be in the name or the label, in any order */
export function matches(item, words) {
  const text = `${item.name} ${item.label}`.toLocaleLowerCase();
  return words.toLocaleLowerCase().split(/\s+/).every((word) => text.includes(word));
}

export function arranged(items, view) {
  const group = groupOf(view.group);
  const sort = sortOf(view.sort);
  const way = sort.down === view.turned ? 1 : -1;
  return items
    .filter((item) => group.holds(item) && (!view.label || item.label === view.label) && matches(item, view.words))
    .map((item) => ({ item, value: sort.value(item) }))
    .sort((a, b) => way * compare(a.value, b.value) || b.item.number - a.item.number)
    .map(({ item }) => item);
}

/* Whether what an item says about itself can change its place while it stays in the library */
export const isLively = (view) => view.sort !== 'added' || view.group !== 'all' || view.label !== '' || view.words !== '';

export function totals(items) {
  const sum = { down: 0, up: 0, counts: Object.fromEntries(GROUPS.map(({ name }) => [name, 0])), labels: new Map() };
  for (const item of items) {
    sum.down += item.downloadRate;
    sum.up += item.uploadRate;
    for (const { name, holds } of GROUPS) sum.counts[name] += holds(item) ? 1 : 0;
    if (item.label) sum.labels.set(item.label, (sum.labels.get(item.label) ?? 0) + 1);
  }
  return sum;
}

/* The items from one to another as they stand in the list, for choosing many at once */
export function between(order, from, to) {
  const ends = [order.indexOf(from), order.indexOf(to)];
  return ends.includes(-1) ? [to] : order.slice(Math.min(...ends), Math.max(...ends) + 1);
}

/* Whether `minute` of the day lies in the time for slower speeds, which may go past midnight */
export function isSlowTime({ slowByTime, slowFrom, slowUntil }, minute) {
  if (!slowByTime || slowFrom === slowUntil) return false;
  return slowFrom < slowUntil ? minute >= slowFrom && minute < slowUntil : minute >= slowFrom || minute < slowUntil;
}

export const clockOf = (minute) => `${String(Math.floor(minute / 60)).padStart(2, '0')}:${String(minute % 60).padStart(2, '0')}`;

export function minuteOf(text) {
  const [, hours, minutes] = /^(\d{1,2}):(\d{2})/.exec(text) ?? [];
  const minute = Number(hours) * 60 + Number(minutes);
  return minute >= 0 && minute < 1440 ? minute : 0;
}

/* What a link leads to: an item, a person or a channel */
export function kindOfLink(text) {
  if (!text.startsWith('pudn://')) return 'none';
  const way = text.slice(7);
  return way.startsWith('drop/') ? 'person' : way.startsWith('channel/') ? 'channel' : 'item';
}
