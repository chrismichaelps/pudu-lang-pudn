/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The strip above the library, which finds items and acts on chosen ones, and the line below it with the totals. */

import { reasonOf } from './bridge.js';
import { bytes } from './format.js';
import { chooseNone, chosenItems, currentView, entriesForMany, setView, turnMany } from './library.js';
import { byId, iconButton, make, menuFrom, say, setIcon } from './pieces.js';
import { isSlow, preferences, save, speedText, turnSlow } from './settings.js';
import { FIRST_VIEW, GROUPS, SORTS } from './view.js';

const VIEW_KEY = 'pudn.view';
const RATES = [0, 250_000, 500_000, 1_000_000, 2_000_000, 5_000_000, 10_000_000];
const chips = new Map();
let sum = null;

/* The order is remembered; a search or a group is not, so that nothing seems to be missing the next day */
function restored() {
  try {
    const { sort, turned } = JSON.parse(localStorage.getItem(VIEW_KEY)) ?? {};
    if (SORTS.some(({ name }) => name === sort)) setView({ sort, turned: Boolean(turned) });
  } catch {
    /* Without a remembered order the first one stays */
  }
}

function change(some) {
  setView(some);
  const { sort, turned } = currentView();
  try {
    localStorage.setItem(VIEW_KEY, JSON.stringify({ sort, turned }));
  } catch {
    /* The order holds until the app closes */
  }
  paint();
}

function sortMenu() {
  const view = currentView();
  menuFrom(byId('sort'), [
    ...SORTS.map(({ name, label }) => ({ label, checked: view.sort === name, run: () => change({ sort: name, turned: false }) })),
    null,
    { label: 'Turn round', icon: 'sort', run: () => change({ turned: !view.turned }) },
  ]);
}

function labelMenu() {
  const view = currentView();
  const labels = [...(sum?.labels ?? new Map())].sort(([a], [b]) => a.localeCompare(b));
  menuFrom(byId('labels'), [
    { label: 'Every label', checked: view.label === '', run: () => change({ label: '' }) },
    ...(labels.length > 0 ? [null] : []),
    ...labels.map(([label, count]) => ({ label: `${label} (${count})`, checked: view.label === label, run: () => change({ label }) })),
  ]);
}

export function find() {
  byId('search').focus();
  byId('search').select();
}

/* Shows everything again; false when it already did */
export function clearFinder() {
  const view = currentView();
  if (!view.words && !view.label && view.group === 'all') return false;
  byId('search').value = '';
  change({ group: FIRST_VIEW.group, label: '', words: '' });
  return true;
}

function rateMenu(button, name, title) {
  const now = preferences()?.[name] ?? 0;
  const rates = RATES.includes(now) ? RATES : [...RATES, now];
  menuFrom(button, rates.map((rate) => ({
    label: rate === 0 ? `${title}: no limit` : speedText(rate),
    checked: rate === now,
    run: () => save({ [name]: rate }).catch((problem) => say(reasonOf(problem), true)),
  })));
}

function paint() {
  if (!sum) return;
  const view = currentView();
  for (const { name } of GROUPS) {
    const chip = chips.get(name);
    chip.root.setAttribute('aria-pressed', String(view.group === name));
    chip.count.textContent = String(sum.counts[name]);
    chip.root.hidden = name === 'trouble' && sum.counts.trouble === 0 && view.group !== 'trouble';
  }
  byId('labels').hidden = sum.labels.size === 0 && !view.label;
  byId('labels').classList.toggle('on', view.label !== '');
  byId('labels').title = view.label ? `Label: ${view.label}` : 'Labels';
  const chosen = chosenItems().length;
  byId('finder').classList.toggle('choosing', chosen > 0);
  byId('chosen-count').textContent = chosen === 1 ? '1 chosen' : `${chosen} chosen`;
  const limits = preferences();
  const capped = (name, slowName) => (limits ? limits[isSlow() ? slowName : name] : 0);
  const speed = (arrow, rate, limit) => `${arrow} ${bytes(rate)}/s${limit > 0 ? ` of ${bytes(limit)}/s` : ''}`;
  byId('sum-down').textContent = speed('↓', sum.down, capped('downloadLimit', 'slowDownload'));
  byId('sum-up').textContent = speed('↑', sum.up, capped('uploadLimit', 'slowUpload'));
  byId('sum-items').textContent = `${sum.counts.downloading} downloading, ${sum.counts.sharing} sharing`;
  byId('slow').classList.toggle('on', isSlow());
  byId('slow').setAttribute('aria-pressed', String(isSlow()));
}

export function show(totals) {
  if (totals) sum = totals;
  paint();
}

for (const { name, label } of GROUPS) {
  const root = make('button', 'chip', label);
  const count = make('b');
  root.type = 'button';
  root.append(count);
  root.addEventListener('click', () => change({ group: name }));
  chips.set(name, { root, count });
  byId('groups').append(root);
}
setIcon(byId('labels'), 'tag', 'Labels');
setIcon(byId('sort'), 'sort', 'Sort');
setIcon(byId('slow'), 'slow', 'Slower speeds');
byId('sort').addEventListener('click', sortMenu);
byId('labels').addEventListener('click', labelMenu);
byId('slow').addEventListener('click', turnSlow);
byId('sum-down').addEventListener('click', () => rateMenu(byId('sum-down'), 'downloadLimit', 'Downloads'));
byId('sum-up').addEventListener('click', () => rateMenu(byId('sum-up'), 'uploadLimit', 'Uploads'));
byId('search').addEventListener('input', () => change({ words: byId('search').value.trim() }));
byId('search').addEventListener('keydown', (event) => {
  if (event.key !== 'Escape') return;
  if (!clearFinder()) byId('search').blur();
  event.stopPropagation();
});

const go = iconButton('play', 'Resume chosen items');
const stop = iconButton('pause', 'Pause chosen items');
const more = iconButton('more', 'More for chosen items');
const none = make('button', 'pill small', 'Done');
none.type = 'button';
go.addEventListener('click', () => turnMany(chosenItems(), true));
stop.addEventListener('click', () => turnMany(chosenItems(), false));
more.addEventListener('click', () => menuFrom(more, entriesForMany(chosenItems())));
none.addEventListener('click', chooseNone);
byId('chosen-acts').append(go, stop, more, none);
restored();
