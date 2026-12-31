/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Everything about one item: what it is, its files, where it comes from, and rules of its own. */

import { call, copy, reasonOf } from './bridge.js';
import { fileChooser } from './files.js';
import { bytes, copiesText, date, duration, facts, goalText, isDone, rootOf, times } from './format.js';
import { itemOf } from './library.js';
import { byId, fill, make, say, tabsOf, setIcon } from './pieces.js';
import { preferences } from './settings.js';
import { ratioOf } from './view.js';

const MEGABYTE = 1_000_000;
const SOURCES_SHOWN = 200;
const TABS = { about: paintAbout, files: paintFiles, sources: paintSources, rules: () => {} };
const WAYS = { direct: 'Direct', relay: 'Through a relay', web: 'Web server' };
const panel = byId('details-panel');
const paintChooser = fileChooser(byId('details-files'), () => itemsChanged());
let id = '';
let tab = 'about';
let asking = false;

const attempt = (work, done) => work().then(() => done && say(done), (problem) => say(reasonOf(problem), true));

export function openDetails(item, first = 'about') {
  id = item.id;
  byId('details-files').hidden = true;
  fillRules(item);
  turnTo(first);
  if (!panel.open) panel.showModal();
}

const turnTo = tabsOf(byId('details-tabs'), (button) => button.getAttribute('aria-controls'), (name) => {
  tab = name;
  itemsChanged();
});

export async function itemsChanged() {
  if (!panel.open && !id) return;
  const item = itemOf(id);
  if (!item) {
    panel.close();
    return;
  }
  const { word, percent, details } = facts(item);
  byId('details-title').textContent = item.name || 'Getting details';
  byId('details-state').textContent = [item.state === 'error' ? item.error : word, percent, ...details].filter(Boolean).join(' • ');
  if (asking) return;
  asking = true;
  const about = await call('details', { id }).catch(() => null);
  if (about && item.id === id) await TABS[tab](item, about);
  asking = false;
}

/* How much of each stretch is here, from the beginning of the content to its end */
function paintMap(map, item) {
  const canvas = byId('details-map');
  const width = canvas.width = Math.max(1, Math.round(canvas.clientWidth * devicePixelRatio));
  const height = canvas.height = Math.round(canvas.clientHeight * devicePixelRatio);
  const draw = canvas.getContext('2d');
  for (let at = 0; at < map.length; at += 1) {
    const from = Math.floor((width * at) / map.length);
    draw.fillStyle = `rgb(255 255 255 / ${0.1 + 0.082 * Number(map[at])})`;
    draw.fillRect(from, 0, Math.ceil((width * (at + 1)) / map.length) - from, height);
  }
  canvas.setAttribute('aria-label', `${item.doneBlocks} of ${item.blockCount} blocks are here`);
  canvas.hidden = map.length === 0;
}

function goalNow(item) {
  if (!item.ownGoal && !item.downloaded) return 'until you stop it';
  const usual = { ratio: preferences()?.goalRatio ?? 0, seconds: preferences()?.goalSeconds ?? 0 };
  return goalText(item.ownGoal ? { ratio: item.goalRatio, seconds: item.goalSeconds } : usual);
}

function paintAbout(item, { map, copies, sharedSeconds }) {
  paintMap(map, item);
  const facts = [
    ['Size', `${bytes(item.totalBytes)} in ${item.fileCount === 1 ? '1 file' : `${item.fileCount} files`}`],
    ['Blocks', item.blockCount > 0 ? `${item.doneBlocks} of ${item.blockCount}` : ''],
    ['Downloaded', item.downloaded ? bytes(item.doneBytes) : ''],
    ['Given to others', `${bytes(item.uploadedBytes)}, ${times(ratioOf(item))}`],
    ['Shared for', isDone(item) || sharedSeconds > 0 ? duration(sharedSeconds) : ''],
    ['Shared', item.goalMet ? 'enough, and paused' : goalNow(item)],
    ['To be had', item.downloaded && !isDone(item) ? copiesText(copies) : ''],
    ['Added', date(item.addedAt)],
    ['Finished', item.downloaded ? date(item.finishedAt) : ''],
    ['Kept at', item.path],
    ['Signed by', item.signed ? item.publisherKey : ''],
    ['Identifier', rootOf(item)],
  ].filter(([, value]) => value);
  const list = byId('details-facts');
  const seen = JSON.stringify(facts);
  if (list.dataset.seen === seen) return;
  list.dataset.seen = seen;
  list.replaceChildren(...facts.flatMap(([name, value]) => [make('dt', '', name), make('dd', '', value)]));
}

async function paintFiles(item) {
  const files = await call('files', { id }).catch(() => []);
  if (item.id !== id || files.length === 0) return;
  byId('details-files').hidden = tab !== 'files';
  paintChooser(item, files);
}

function sourceLine() {
  const line = make('li', 'source');
  const [name, state, given] = [make('b'), make('span'), make('span', 'size')];
  line.append(name, state, given);
  line.refresh = (source) => {
    const word = source.banned ? 'Sent damaged data' : source.active ? 'Connected' : source.failures > 0 ? 'Did not answer' : 'Known';
    line.classList.toggle('off', !source.active);
    name.textContent = source.address;
    state.textContent = [WAYS[source.kind] ?? source.kind, word].join(' • ');
    given.textContent = source.givenBytes > 0 ? `${bytes(source.givenBytes)}${source.rate > 0 ? `, ${bytes(source.rate)}/s` : ''}` : '';
  };
  return line;
}

function paintSources(item, { sources }) {
  const some = [...sources].sort((a, b) => Number(b.active) - Number(a.active) || b.rate - a.rate || b.givenBytes - a.givenBytes).slice(0, SOURCES_SHOWN);
  fill(byId('source-list'), some, (source) => source.number, () => '', sourceLine);
  byId('source-none').hidden = some.length > 0;
}

function fillRules(item) {
  const speed = (rate) => (rate > 0 ? String(rate / MEGABYTE) : '');
  byId('rule-down').value = speed(item.downloadLimit);
  byId('rule-up').value = speed(item.uploadLimit);
  byId('rule-goal').value = !item.ownGoal ? 'usual' : item.goalRatio > 0 || item.goalSeconds > 0 ? 'own' : 'never';
  byId('rule-ratio').value = item.goalRatio > 0 ? String(item.goalRatio / 100) : '';
  byId('rule-hours').value = item.goalSeconds > 0 ? String(item.goalSeconds / 3600) : '';
  showGoal();
}

function showGoal() {
  byId('rule-own').hidden = byId('rule-goal').value !== 'own';
}

const numberOf = (field, unit) => Math.max(0, Math.round((Number(byId(field).value) || 0) * unit));
const GOALS = {
  usual: () => call('wish', { id, wish: 'usual-goal' }),
  never: () => call('goal', { id, ratio: 0, seconds: 0 }),
  own: () => call('goal', { id, ratio: numberOf('rule-ratio', 100), seconds: numberOf('rule-hours', 3600) }),
};

byId('details-rules').addEventListener('submit', (event) => {
  event.preventDefault();
  attempt(async () => {
    await call('limit', { id, download: numberOf('rule-down', MEGABYTE), upload: numberOf('rule-up', MEGABYTE) });
    await GOALS[byId('rule-goal').value]();
  }, 'Saved for this item');
});
byId('rule-goal').addEventListener('change', showGoal);

byId('source-form').addEventListener('submit', (event) => {
  event.preventDefault();
  const text = byId('source-address').value.trim();
  if (!text) return;
  attempt(async () => {
    await call('addSource', { id, text });
    byId('source-address').value = '';
    await itemsChanged();
  }, 'PUDN will ask there');
});

byId('details-copy').addEventListener('click', () => attempt(() => copy(itemOf(id).link), 'Link copied'));
panel.addEventListener('close', () => { id = ''; });
setIcon(byId('details-close'), 'close', 'Close');
byId('details-close').addEventListener('click', () => panel.close());
