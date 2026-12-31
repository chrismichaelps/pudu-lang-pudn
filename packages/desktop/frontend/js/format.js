/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Words and numbers for peers. No page, no calls: every function here is pure. */

const UNITS = ['B', 'KB', 'MB', 'GB', 'TB'];
const MEDIA_ORDER = ['video', 'audio', 'image'];
const DONE_STATES = new Set(['seeding', 'partial']);

export function bytes(count) {
  let value = Math.max(0, count);
  let unit = 0;
  while (value >= 1000 && unit < UNITS.length - 1) {
    value /= 1000;
    unit += 1;
  }
  return `${unit === 0 || value >= 100 ? Math.round(value) : value.toFixed(1)} ${UNITS[unit]}`;
}

export function clock(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return '0:00';
  const whole = Math.floor(seconds);
  const hours = Math.floor(whole / 3600);
  const minutes = Math.floor(whole / 60) % 60;
  const rest = String(whole % 60).padStart(2, '0');
  return hours > 0 ? `${hours}:${String(minutes).padStart(2, '0')}:${rest}` : `${minutes}:${rest}`;
}

export function remaining(bytesLeft, rate) {
  if (rate <= 0 || bytesLeft <= 0) return '';
  const minutes = bytesLeft / rate / 60;
  if (minutes < 1) return 'under 1 min left';
  if (minutes < 90) return `${Math.round(minutes)} min left`;
  if (minutes < 48 * 60) return `${Math.round(minutes / 60)} hours left`;
  return `${Math.round(minutes / 1440)} days left`;
}

export function duration(seconds) {
  if (seconds < 60) return seconds > 0 ? 'under 1 minute' : 'not yet';
  const [count, word] = seconds < 5400 ? [seconds / 60, 'minute'] : seconds < 172800 ? [seconds / 3600, 'hour'] : [seconds / 86400, 'day'];
  return `${Math.round(count)} ${word}${Math.round(count) === 1 ? '' : 's'}`;
}

export const date = (seconds) => (seconds > 0 ? new Date(seconds * 1000).toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' }) : '');
export const times = (ratio) => `${ratio >= 10 ? Math.round(ratio) : ratio.toFixed(2)}×`;

/* `copies` is in hundredths, and tells of the others only */
export function copiesText(copies) {
  if (copies <= 0) return 'nobody here now has any of it';
  if (copies < 100) return `${copies}% of it can be had from others now`;
  const whole = (copies / 100).toFixed(copies % 100 === 0 ? 0 : 1);
  return `${whole} ${whole === '1' ? 'copy' : 'copies'} among others now`;
}

export function goalText({ ratio, seconds }) {
  const parts = [ratio > 0 ? `it was shared ${times(ratio / 100)}` : '', seconds > 0 ? `${duration(seconds)} have passed` : ''].filter(Boolean);
  return parts.length > 0 ? `until ${parts.join(' or ')}` : 'until you stop it';
}

/* One line on how the app stands towards people outside this network */
export function networkText({ directory, nodes, routerOpen, address }) {
  if (!directory) return 'Only people you give a link to can reach you.';
  const found = nodes > 0 ? 'People outside this network can find what you share' : 'No entry point has answered yet, so only this network and direct links work';
  const way = routerOpen ? `, and reach you at ${address || 'the port your router opened'}` : '';
  return `${found}${nodes > 0 ? way : ''}.`;
}

export const peers = (count) => (count === 1 ? '1 peer' : `${count} peers`);
/* The digest an object is known by, which ends its identifier */
export const rootOf = (item) => item.objectId.slice(item.objectId.lastIndexOf(':') + 1);
export const isDone = (item) => DONE_STATES.has(item.state);
export const share = (item) => (item.totalBytes > 0 ? Math.min(1, item.doneBytes / item.totalBytes) : 0);
export const baseName = (path) => path.slice(path.lastIndexOf('/') + 1);

const percent = (part) => `${Math.floor(part * 100)}%`;
/* A rate that is fading out says nothing any more */
const LEAST_RATE = 100;
const speeds = (item) => [
  item.downloadRate >= LEAST_RATE ? `↓ ${bytes(item.downloadRate)}/s` : '',
  item.uploadRate >= LEAST_RATE ? `↑ ${bytes(item.uploadRate)}/s` : '',
];

/* What others learn about where shared photos and films were taken */
const place = (item) => {
  if (item.downloaded) return '';
  return item.uncheckedFiles > 0 ? 'Place not checked' : item.cleanedFiles > 0 ? 'Place left out' : '';
};
export const linkNote = (item) => (place(item) && item.uncheckedFiles > 0
  ? 'Link copied. PUDN could not check whether this shows where it was taken.'
  : 'Link copied. Send it to anyone who has PUDN.');

/* What a row says under its name, by state: a word, how much is done when that is worth a bar, and details */
const FACTS = {
  queued: (item) => (item.totalBytes > 0 && item.doneBytes > 0 && item.doneBytes < item.totalBytes
    ? ['Waiting for its turn', share(item), [`${bytes(item.doneBytes)} / ${bytes(item.totalBytes)}`]]
    : ['Waiting for its turn', null, [item.totalBytes > 0 ? bytes(item.totalBytes) : '']]),
  moving: (item) => ['Moving files', null, [bytes(item.totalBytes)]],
  hashing: (item) => ['Preparing', item.blockCount > 0 ? item.doneBlocks / item.blockCount : null, [item.totalBytes > 0 ? bytes(item.totalBytes) : '']],
  resolving: (item) => [item.peers > 0 ? 'Getting details' : 'Looking for peers', null, []],
  downloading: (item) => [
    item.peers > 0 ? 'Downloading' : 'Waiting for peers',
    share(item),
    [`${bytes(item.doneBytes)} / ${bytes(item.totalBytes)}`, item.peers > 0 ? peers(item.peers) : '', ...speeds(item), remaining(item.totalBytes - item.doneBytes, item.downloadRate)],
  ],
  verifying: (item) => ['Checking', item.totalBytes > 0 ? Math.min(1, item.checkedBytes / item.totalBytes) : null, [bytes(item.totalBytes)]],
  seeding: (item) => ['Sharing', null, [bytes(item.totalBytes), place(item), item.peers > 0 ? peers(item.peers) : '', ...speeds(item)]],
  partial: (item) => ['Sharing', null, ['Chosen files only', `${bytes(item.doneBytes)} / ${bytes(item.totalBytes)}`, item.peers > 0 ? peers(item.peers) : '', ...speeds(item)]],
  paused: (item) => (item.downloaded && share(item) < 1
    ? ['Paused', share(item), [`${bytes(item.doneBytes)} / ${bytes(item.totalBytes)}`]]
    : [item.goalMet ? 'Shared enough' : 'Not sharing', null, [bytes(item.totalBytes), place(item)]]),
};

export function facts(item) {
  const [word, part, details] = (FACTS[item.state] ?? (() => ['', null, []]))(item);
  return { word, part, percent: part === null ? '' : percent(part), details: details.filter(Boolean) };
}

export function mediaOf(files) {
  return files.filter((file) => MEDIA_ORDER.includes(file.kind));
}

/* Videos before tracks before pictures, so a cover never opens ahead of its album */
export function playlist(files) {
  const media = mediaOf(files);
  const kind = MEDIA_ORDER.find((name) => media.some((file) => file.kind === name));
  return media.filter((file) => file.kind === kind);
}

/* What can be played first, then the rest, each in its own order */
export function inViewingOrder(files) {
  const media = mediaOf(files);
  return [...media, ...files.filter((file) => !media.includes(file))];
}

/* The picture most likely to be the artwork */
export function artworkFile(files) {
  const pictures = files.filter((file) => file.kind === 'image' && file.doneBytes >= file.length);
  return pictures.find((file) => /cover|poster|folder|front/i.test(baseName(file.path))) ?? pictures[0] ?? null;
}

/* A steady colour for things with no picture, from pairs that hold white text */
const TONES = [['#1f3b5c', '#4f8fc0'], ['#4a1f3d', '#b4557f'], ['#173f3f', '#3b9a8c'], ['#3b2a5e', '#8468c4'], ['#5a2a1c', '#cc6f48'], ['#26324a', '#6d80a8']];

export function tone(id) {
  const [from, to] = TONES[(parseInt(id.slice(-6), 16) || 0) % TONES.length];
  return `linear-gradient(105deg, ${from}, ${to})`;
}
