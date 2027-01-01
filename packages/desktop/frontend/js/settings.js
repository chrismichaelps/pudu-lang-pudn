/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* What a person set, the panel to change it, and which speeds count now. */

import { call, listen, reasonOf } from './bridge.js';
import { bytes, networkText } from './format.js';
import { byId, say } from './pieces.js';
import { clockOf, isSlowTime, minuteOf } from './view.js';

const MEGABYTE = 1_000_000;
const HOUR = 3600;
const PACE_MILLIS = 15_000;
let saved = null;
let byHand = null;                  /* What a person chose about the slower speeds, until the timetable changes them */
let slow = false;
let onTime = false;
let changed = () => {};

export const preferences = () => saved;
export const isSlow = () => slow;
export const onChange = (handler) => { changed = handler; };

/* A field with a unit: how it is shown, and what is kept */
const FIELDS = {
  down: ['downloadLimit', MEGABYTE],
  up: ['uploadLimit', MEGABYTE],
  'slow-down': ['slowDownload', MEGABYTE],
  'slow-up': ['slowUpload', MEGABYTE],
  many: ['downloadsAtOnce', 1],
  patience: ['patience', 1],
  ratio: ['goalRatio', 100],
  hours: ['goalSeconds', HOUR],
};
const BOXES = { announce: 'announce', place: 'leaveOutPlace', sign: 'signShares', first: 'chooseFirst', notify: 'notifyDone', 'by-time': 'slowByTime' };
const CLOCKS = { from: 'slowFrom', until: 'slowUntil' };
const field = (id) => byId(`set-${id}`);

/* The end of a path says which folder it is, so that is the part in view */
function showFolder(id, path) {
  field(id).value = path;
  requestAnimationFrame(() => { field(id).scrollLeft = field(id).scrollWidth; });
}

export async function load() {
  saved = await call('preferences');
  await keepPace(true);
}

/* The slower speeds follow the timetable; a choice by hand holds until the timetable says something new */
export async function keepPace(again = false) {
  if (!saved) return;
  const time = new Date();
  const due = isSlowTime(saved, time.getHours() * 60 + time.getMinutes());
  if (due !== onTime) byHand = null;
  onTime = due;
  const wanted = byHand ?? due;
  if (wanted === slow && !again) return;
  slow = wanted;
  await call('pace', { slow }).catch((problem) => say(reasonOf(problem), true));
  changed();
}
setInterval(keepPace, PACE_MILLIS);

export async function turnSlow() {
  byHand = !slow;
  await keepPace();
  say(slow ? `Slower speeds: ↓ ${speedText(saved.slowDownload)}, ↑ ${speedText(saved.slowUpload)}` : 'Usual speeds again');
}

export const speedText = (rate) => (rate > 0 ? `${bytes(rate)}/s` : 'no limit');

export async function save(some) {
  saved = await call('setPreferences', { ...saved, ...some });
  await keepPace(true);
  return saved;
}

export async function openSettings() {
  saved = await call('preferences');
  for (const [id, [name, unit]] of Object.entries(FIELDS)) field(id).value = saved[name] > 0 ? String(saved[name] / unit) : '';
  for (const [id, name] of Object.entries(BOXES)) field(id).checked = saved[name];
  for (const [id, name] of Object.entries(CLOCKS)) field(id).value = clockOf(saved[name]);
  field('relay').value = saved.relay;
  byId('settings-fault').textContent = '';
  byId('network-state').textContent = await call('network').then(networkText, () => '');
  if (!byId('settings-panel').open) byId('settings-panel').showModal();
  byId('settings-form').scrollTop = 0;
  showFolder('folder', saved.downloadDir);
  showFolder('watch', saved.watchFolder);
}

byId('settings-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  const some = { downloadDir: field('folder').value, watchFolder: field('watch').value, relay: field('relay').value.trim() };
  for (const [id, [name, unit]] of Object.entries(FIELDS)) some[name] = Math.round((Number(field(id).value) || 0) * unit);
  for (const [id, name] of Object.entries(BOXES)) some[name] = field(id).checked;
  for (const [id, name] of Object.entries(CLOCKS)) some[name] = minuteOf(field(id).value);
  try {
    await save(some);
    byId('settings-panel').close();
    say('Settings saved');
  } catch (problem) {
    byId('settings-fault').textContent = reasonOf(problem);
  }
});

const choose = (dialog) => call('choose', { dialog }).catch((problem) => say(reasonOf(problem), true));
listen('folder', (path) => showFolder('folder', path));
listen('watch', (path) => showFolder('watch', path));
byId('pick-folder').addEventListener('click', () => choose('downloads'));
byId('pick-watch').addEventListener('click', () => choose('watch'));
byId('drop-watch').addEventListener('click', () => showFolder('watch', ''));
byId('settings-cancel').addEventListener('click', () => byId('settings-panel').close());
