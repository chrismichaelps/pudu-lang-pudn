/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The library: one wide row for each item. Only the rows near what can be seen are on the page. */

import { call, copy, reasonOf } from './bridge.js';
import { priorityButton } from './files.js';
import { baseName, bytes, facts, inViewingOrder, linkNote, playlist, share, tone } from './format.js';
import { icon } from './icons.js';
import { ask, askText, byId, iconButton, make, menuFrom, openMenu, say, setIcon } from './pieces.js';
import { find, forget, pictureOf } from './posters.js';
import { span } from './span.js';
import { arranged, between, FIRST_VIEW, isLively, totals } from './view.js';

const STOPPED = new Set(['paused', 'error']);
const OVER_PIXELS = 600;            /* Rows this far outside the window are on the page too */
const FILES_AT_ONCE = 200;
const FILES_KEPT = 50;              /* A longer list is asked for again when its row comes back */
const REST_FACTOR = 8;              /* A list that took long to get is asked for less often */
const SETTLE_MILLIS = 3000;         /* Rows trade places by speed or progress no more often than this */
const list = byId('rows');
const scroller = byId('library');
const rows = new Map();
const open = new Set();
const chosen = new Set();           /* Ids of the items that are acted on together */
let anchor = '';                    /* Where a choice of many begins */
let view = { ...FIRST_VIEW };
let restless = false;
let settled = 0;
let order = [];                     /* As the view arranges them */
let shown = [];
let size = null;
/* What other screens do, given by the page that connects them */
const does = { play() {}, watch() {}, details() {}, send() {}, publish() {}, painted() {}, finished() {} };
let watched = '';

export const itemOf = (id) => rows.get(id)?.item ?? null;
export const filesOf = (id) => rows.get(id)?.files ?? [];
/* The files of this item are kept up to date though its row may be out of sight */
export function follow(id) {
  const row = rows.get(id);
  watched = id;
  if (row && row.files.length === 0 && wantsFiles(row)) refreshFiles(row);
}
export const connect = (handlers) => Object.assign(does, handlers);
export const currentView = () => view;
export const chosenItems = () => order.filter((row) => chosen.has(row.item.id)).map((row) => row.item);
const everyItem = () => [...rows.values()].map((row) => row.item);

async function attempt(work, done = '') {
  try {
    await work();
    if (done) say(done);
  } catch (problem) {
    say(reasonOf(problem), true);
  }
}

export function copyLink(item) {
  if (item.link) attempt(() => copy(item.link), linkNote(item));
}

async function removeItem(item) {
  const choices = item.downloaded
    ? [{ label: 'Remove', value: 'keep' }, { label: 'Remove and delete file', value: 'delete', danger: true }]
    : [{ label: 'Stop sharing', value: 'keep', danger: true }];
  const text = item.downloaded ? 'You can keep the downloaded file on this computer.' : 'Your file stays where it is. People with the link can no longer get it from you.';
  const answer = await ask(item.downloaded ? `Remove “${item.name}”?` : `Stop sharing “${item.name}”?`, text, choices);
  if (answer) attempt(() => call('remove', { id: item.id, deleteData: answer === 'delete' }));
}

export async function removeMany(items) {
  if (items.length === 1) return removeItem(items[0]);
  const choices = [{ label: 'Remove', value: 'keep' }];
  if (items.some((item) => item.downloaded)) choices.push({ label: 'Remove and delete downloads', value: 'delete', danger: true });
  const answer = await ask(`Remove ${items.length} items?`, 'Files that you shared from this computer always stay where they are.', choices);
  if (answer) await each(items, (item) => call('remove', { id: item.id, deleteData: answer === 'delete' && item.downloaded }));
  return undefined;
}

/* One after another; what goes wrong is said once for each sentence */
async function each(items, work) {
  const problems = new Set();
  for (const item of items) await work(item).catch((problem) => problems.add(reasonOf(problem)));
  for (const problem of problems) say(problem, true);
}

const wish = (items, name) => each(items, (item) => call('wish', { id: item.id, wish: name }));

async function labelMany(items) {
  const now = items.every((item) => item.label === items[0].label) ? items[0].label : '';
  const label = await askText('Label', 'Items with the same label can be shown together. Leave it empty for none.', { value: now, known: [...totals(everyItem()).labels.keys()], most: 60 });
  if (label !== null) await each(items, (item) => call('label', { id: item.id, text: label }));
}

const isArriving = (item) => item.downloaded && share(item) < 1;

function orderEntries(items) {
  return [['First', 'first', 'high'], ['Earlier', 'earlier', 'high'], ['Later', 'later', 'low'], ['Last', 'last', 'low']].map(([label, name, picture]) => ({
    label,
    icon: picture,
    /* Several keep the order they have among them */
    run: () => wish(name === 'first' || name === 'later' ? [...items].sort((a, b) => b.turn - a.turn) : [...items].sort((a, b) => a.turn - b.turn), name),
  }));
}

/* What can be done with one item or with many of them */
function commonEntries(items, reopen) {
  const arriving = items.filter(isArriving);
  const downloads = items.filter((item) => item.downloaded);
  const known = items.filter((item) => item.blockCount > 0);
  return [
    arriving.length > 0 && { label: 'Start now', icon: 'bolt', run: () => wish(arriving, 'start') },
    arriving.length > 0 && { label: 'Download order…', icon: 'sort', run: () => reopen(orderEntries(arriving)) },
    { label: 'Label…', icon: 'tag', run: () => labelMany(items) },
    downloads.length > 0 && { label: 'Move files…', icon: 'folder', run: () => attempt(() => call('moveTo', { ids: downloads.map((item) => item.id) })) },
    known.length > 0 && { label: 'Check files', icon: 'verify', run: () => wish(known, 'check') },
  ];
}

const present = (entries) => entries.filter((entry) => entry !== undefined && entry !== '' && entry !== false);
/* A second menu takes the place of the first */
const reopener = () => {
  const { left, top } = byId('menu').style;
  return (entries) => openMenu(entries, parseFloat(left), parseFloat(top));
};

export function entriesForMany(items) {
  if (items.length === 1) return entriesFor(items[0]);
  return present([
    { label: 'Resume', icon: 'play', run: () => turnMany(items, true) },
    { label: 'Pause', icon: 'pause', run: () => turnMany(items, false) },
    { label: 'Copy links', icon: 'link', run: () => attempt(() => copy(items.map((item) => item.link).filter(Boolean).join('\n')), 'Links copied') },
    { label: 'Send to somebody…', icon: 'send', run: () => does.send(items) },
    null,
    ...commonEntries(items, (entries) => reopener()(entries)),
    null,
    { label: `Remove ${items.length} items…`, icon: 'trash', danger: true, run: () => removeMany(items) },
  ]);
}

function entriesFor(item) {
  const target = { id: item.id };
  const paused = item.state === 'paused';
  const known = item.blockCount > 0;
  return present([
    { label: 'Details', icon: 'info', run: () => does.details(item) },
    item.link && { label: 'Copy link', icon: 'link', run: () => copyLink(item) },
    known && { label: 'Send to somebody…', icon: 'send', run: () => does.send([item]) },
    known && { label: 'Publish in a channel…', icon: 'channel', run: () => does.publish(item, reopener()) },
    item.link && { label: 'Save .pudn file…', icon: 'file', run: () => attempt(() => call('saveDescriptor', target)) },
    { label: 'Show in folder', icon: 'folder', run: () => attempt(() => call('reveal', target)) },
    null,
    item.state === 'error'
      ? { label: 'Try again', icon: 'retry', run: () => attempt(() => call('resume', target)) }
      : { label: paused ? 'Resume' : 'Pause', icon: paused ? 'play' : 'pause', run: () => attempt(() => call(paused ? 'resume' : 'pause', target)) },
    ...commonEntries([item], (entries) => reopener()(entries)),
    { label: 'Watch blocks', icon: 'pulse', run: () => does.watch(item) },
    null,
    { label: chosen.has(item.id) ? 'Take out of choice' : 'Choose', icon: 'check', run: () => choose(item.id, 'toggle') },
    { label: item.downloaded ? 'Remove…' : 'Stop sharing…', icon: 'trash', danger: true, run: () => removeItem(item) },
  ]);
}

/* Choosing: one more or one less, or everything from the last one to this one */
function choose(id, way) {
  const ids = order.map((row) => row.item.id);
  if (way === 'range' && anchor) for (const other of between(ids, anchor, id)) chosen.add(other);
  else if (!chosen.delete(id)) chosen.add(id);
  if (way !== 'range') anchor = id;
  repaintChosen();
}

export function chooseAll() {
  for (const row of order) chosen.add(row.item.id);
  repaintChosen();
}

export function chooseNone() {
  if (chosen.size === 0) return false;
  chosen.clear();
  repaintChosen();
  return true;
}

function repaintChosen() {
  for (const row of shown) row.view?.root.classList.toggle('chosen', chosen.has(row.item.id));
  does.painted(null);
}

/* The box says whether the item may move data; an error unchecks it until it is tried again */
export const isOn = (item) => !STOPPED.has(item.state);
export const turn = (item, on) => call(on ? 'resume' : 'pause', { id: item.id });

export async function turnMany(items, on) {
  const wanted = items.filter((item) => isOn(item) !== on);
  await each(wanted, (item) => turn(item, on));
  if (wanted.length === 0) say(on ? 'Everything is already on.' : 'Everything is already paused.');
}

export const turnAll = (on) => turnMany(everyItem(), on);

const entryOf = (item) => ({ item, files: [], filesSeen: '', stale: false, restUntil: 0, asking: false, at: 0, extra: 0, fileCount: FILES_AT_ONCE, view: null });

function build(row) {
  const root = make('li', 'row');
  const face = make('div', 'face');
  const art = make('div', 'art');
  const words = make('div', 'words');
  const name = make('h2', 'name');
  const line = make('div', 'line');
  const power = make('input', 'box');
  const word = make('span', 'word');
  const meter = make('span', 'meter');
  const details = make('span', 'details');
  const label = make('span', 'tag');
  const acts = make('div', 'acts');
  const link = iconButton('link', 'Copy link', 'act');
  const more = iconButton('more', 'More', 'act');
  const start = iconButton('play', 'Play', 'act play');
  const close = iconButton('close', 'Remove', 'act');
  const files = make('ul', 'files');
  const handle = make('button', 'handle');
  power.type = 'checkbox';
  meter.append(make('i'));
  more.setAttribute('aria-haspopup', 'menu');
  handle.type = 'button';
  line.append(power, word, meter, details, label);
  words.append(name, line);
  acts.append(link, more, start, close);
  face.append(words, acts);
  root.append(art, face, files, handle);
  const expand = () => {
    if (row.files.length === 0) return;
    if (!open.delete(row)) open.add(row);
    row.fileCount = FILES_AT_ONCE;
    paint(row);
    refreshFiles(row);
    arrange();
  };

  power.addEventListener('change', () => attempt(() => turn(row.item, power.checked)));
  link.addEventListener('click', () => copyLink(row.item));
  more.addEventListener('click', () => menuFrom(more, entriesFor(row.item)));
  start.addEventListener('click', () => does.play(row.item, playlist(row.files)[0]));
  close.addEventListener('click', () => removeItem(row.item));
  handle.addEventListener('click', expand);
  root.addEventListener('contextmenu', (event) => {
    event.preventDefault();
    openMenu(chosen.has(row.item.id) ? entriesForMany(chosenItems()) : entriesFor(row.item), event.clientX, event.clientY);
  });
  face.addEventListener('click', (event) => {
    if (event.target.closest('button, input')) return;
    if (event.shiftKey) choose(row.item.id, 'range');
    else if (event.metaKey || event.ctrlKey || chosen.size > 0) choose(row.item.id, 'toggle');
    else expand();
  });
  root.addEventListener('pointerenter', () => glow(row.item));
  return { root, face, art, name, power, word, meter, details, label, link, more, start, close, files, handle, lines: new Map() };
}

export function glow(item) {
  const ambient = byId('ambient');
  const picture = item ? pictureOf(item) : '';
  if (picture) ambient.style.backgroundImage = `url("${picture}")`;
  ambient.classList.toggle('lit', Boolean(picture));
}

function fileLine(row, file) {
  const item = row.item;
  const line = make('li', file.selected ? 'file' : 'file off');
  const media = ['video', 'audio', 'image'].includes(file.kind);
  const done = file.doneBytes >= file.length;
  const open = iconButton(media ? 'play' : 'open', `${media ? 'Play' : 'Open'} ${baseName(file.path)}`);
  const run = () => (media ? does.play(row.item, file) : attempt(() => call('openFile', { id: item.id, index: file.index })));
  open.disabled = (!media && !done) || !file.selected;
  open.addEventListener('click', run);
  const label = make('span', 'label', file.path);
  label.title = file.path;
  label.addEventListener('dblclick', () => { if (!open.disabled) run(); });
  line.append(open, label);
  if (!done && file.selected && item.downloaded) {
    const meter = make('span', 'meter');
    meter.append(make('i'));
    meter.firstChild.style.transform = `scaleX(${file.doneBytes / file.length})`;
    line.append(meter);
  }
  line.append(make('span', 'size', bytes(file.length)));
  if (item.downloaded && row.files.length > 1 && file.doneBytes < file.length) line.append(priorityButton(item.id, file, row.files, () => refreshFiles(row)));
  return line;
}

function paintLine({ item, view }) {
  const failed = item.state === 'error';
  const { word, part, percent, details } = facts(item);
  view.power.checked = isOn(item);
  view.power.setAttribute('aria-label', item.downloaded && share(item) < 1 ? `Download ${item.name}` : `Share ${item.name}`);
  view.power.title = failed ? 'Try again' : isOn(item) ? 'Pause' : 'Resume';
  view.word.textContent = failed ? item.error || 'Something went wrong' : word;
  view.word.classList.toggle('bad', failed);
  view.meter.hidden = part === null || failed;
  view.meter.firstChild.style.transform = `scaleX(${part ?? 0})`;
  const count = item.fileCount > 1 ? [`${item.fileCount} files`] : [];
  view.details.replaceChildren(...(failed ? [] : [percent, ...details, ...count].filter(Boolean)).map((text) => make('span', '', text)));
}

/* A line stays as it is until something about its file is different */
function paintFiles(row) {
  const { view, files, item } = row;
  const kept = new Map();
  const wanted = inViewingOrder(files).slice(0, row.fileCount).map((file) => {
    const seen = JSON.stringify([file, item.downloaded, files.length > 1]);
    const old = view.lines.get(file.index);
    const line = old?.seen === seen ? old : { seen, root: fileLine(row, file) };
    kept.set(file.index, line);
    return line.root;
  });
  view.lines = kept;
  if (files.length > row.fileCount) {
    const more = make('button', 'rest', `Show more of ${files.length} files`);
    more.type = 'button';
    more.addEventListener('click', () => {
      row.fileCount += FILES_AT_ONCE;
      paint(row);
      arrange();
    });
    const last = make('li');
    last.append(more);
    wanted.push(last);
  }
  const present = [...view.files.children];
  if (present.length !== wanted.length || present.some((line, at) => line !== wanted[at])) view.files.replaceChildren(...wanted);
}

function paint(row) {
  const { item, files, view } = row;
  if (!view) return;
  const isOpen = open.has(row);
  const first = playlist(files)[0];
  const picture = pictureOf(item);
  view.name.textContent = item.name || 'Getting details';
  view.name.title = item.name;
  view.label.textContent = item.label;
  view.label.hidden = !item.label;
  view.root.classList.toggle('chosen', chosen.has(item.id));
  paintLine(row);
  view.art.style.setProperty('--tone', tone(item.objectId));
  view.art.style.backgroundImage = picture ? `url("${picture}")` : '';
  if (!picture) view.art.innerHTML = icon(first ? first.kind : files.length > 1 ? 'folder' : 'file');
  else view.art.replaceChildren();
  view.link.hidden = !item.link;
  view.start.disabled = !first || item.state === 'error';
  view.start.hidden = files.length > 0 && !first;
  setIcon(view.start, 'play', first ? `Play ${item.name}` : 'Not ready to play yet');
  view.close.title = item.downloaded ? 'Remove' : 'Stop sharing';
  view.root.classList.toggle('open', isOpen);
  view.root.classList.toggle('off', !isOn(item));
  view.handle.hidden = files.length === 0;
  view.handle.setAttribute('aria-expanded', String(isOpen));
  view.handle.setAttribute('aria-label', isOpen ? 'Hide files' : 'Show files');
  view.files.hidden = !isOpen;
  if (isOpen) paintFiles(row);
  else if (view.lines.size > 0) {
    view.lines.clear();
    view.files.replaceChildren();
  }
}

const isFollowed = (row) => open.has(row) || row.item.id === watched;
const wantsFiles = (row) => row.item.blockCount > 0 && (row.view !== null || row.item.id === watched);

async function refreshFiles(row) {
  if (row.asking || Date.now() < row.restUntil) {
    row.stale = true;
    return;
  }
  const began = Date.now();
  row.asking = true;
  row.stale = false;
  const files = await call('files', { id: row.item.id }).catch(() => []);
  row.asking = false;
  row.restUntil = Date.now() + (Date.now() - began) * REST_FACTOR;
  const seen = JSON.stringify(files);
  if (seen !== row.filesSeen) {
    row.filesSeen = seen;
    row.files = files;
    paint(row);
    if (open.has(row)) arrange();
  }
  findPicture(row);
}

function findPicture(row) {
  if (row.view && row.item.blockCount > 0) find(row.item, row.files, () => paint(row), () => row.view !== null);
}

/* What the page has room for, measured on a row that is closed */
function measure() {
  const closed = shown.find((row) => row.view && !open.has(row));
  if (closed && closed.view.root.offsetHeight > 0) {
    const style = getComputedStyle(list);
    size = { height: closed.view.root.offsetHeight, gap: parseFloat(style.rowGap) || 0, columns: style.gridTemplateColumns.split(' ').length };
  }
  return size ?? { height: 136, gap: 10, columns: 1 };
}

function put(row) {
  row.view = build(row);
  paint(row);
  if (wantsFiles(row) && (row.files.length === 0 || row.stale || isFollowed(row))) refreshFiles(row);
  else findPicture(row);
}

function take(row) {
  if (row.view.root.contains(document.activeElement)) list.focus({ preventScroll: true });
  row.view.root.remove();
  row.view = null;
  forget(row.item);
  if (row.files.length > FILES_KEPT && !isFollowed(row)) Object.assign(row, { files: [], filesSeen: '' });
}

/* Puts the rows near what can be seen on the page, and takes the others off it */
export function arrange(again = true) {
  const { height, gap, columns } = measure();
  const extras = new Map();
  for (const row of open) {
    if (row.at < 0) continue;
    if (row.view) row.extra = Math.max(0, row.view.root.offsetHeight - height);
    const line = Math.floor(row.at / columns);
    extras.set(line, Math.max(extras.get(line) ?? 0, row.extra));
  }
  const near = span({ count: order.length, columns, height, gap, extras, top: scroller.scrollTop - list.offsetTop, view: scroller.clientHeight, over: OVER_PIXELS });
  const wanted = order.slice(near.from, near.to);
  const staying = new Set(wanted);
  for (const row of shown) if (row.view && !staying.has(row)) take(row);
  wanted.forEach((row, at) => {
    if (!row.view) put(row);
    if (list.children[at] !== row.view.root) list.insertBefore(row.view.root, list.children[at] ?? null);
    row.view.root.setAttribute('aria-posinset', String(row.at + 1));
    row.view.root.setAttribute('aria-setsize', String(order.length));
  });
  shown = wanted;
  list.style.paddingTop = `${near.before}px`;
  list.style.paddingBottom = `${near.after}px`;
  const real = measure();
  if (again && (real.height !== height || real.gap !== gap || real.columns !== columns)) arrange(false);
}

let due = 0;
function arrangeSoon() {
  due ||= requestAnimationFrame(() => {
    due = 0;
    arrange();
  });
}
scroller.addEventListener('scroll', arrangeSoon, { passive: true });
addEventListener('resize', arrangeSoon);

function drop(id) {
  const row = rows.get(id);
  if (!row) return;
  if (row.view) take(row);
  open.delete(row);
  chosen.delete(id);
  rows.delete(id);
  order = order.filter((other) => other !== row);
}

/* Puts the rows in the order of the view, and leaves those out that it does not hold */
function reorder() {
  for (const row of rows.values()) row.at = -1;
  order = arranged(everyItem(), view).map((item) => rows.get(item.id));
  order.forEach((row, at) => { row.at = at; });
  for (const id of chosen) if (rows.get(id).at < 0) chosen.delete(id);
  restless = false;
  settled = Date.now() + SETTLE_MILLIS;
  byId('nothing').hidden = order.length > 0 || rows.size === 0;
  arrange();
}

export function setView(some) {
  view = { ...view, ...some };
  scroller.scrollTop = 0;
  reorder();
}

/* A row whose state is new has other files ready; an open one shows how far each is */
function renew(row, item) {
  const before = row.item;
  row.item = item;
  if (before.finishedAt === 0 && item.finishedAt > 0 && item.downloaded) does.finished(item);
  paint(row);
  const other = before.state !== item.state || before.blockCount !== item.blockCount;
  if (wantsFiles(row) && (row.files.length === 0 || other || isFollowed(row))) refreshFiles(row);
  else if (other) row.stale = true;
}

const known = { at: 0, epoch: '', arriving: null };

const NOTHING = { at: 0, epoch: '', fresh: true, more: false, removed: [], objects: [] };

/* Asks what is different until nothing is left to tell */
async function catchUp() {
  let problem;
  let update;
  let moved = false;
  do {
    const told = await call('changes', { since: known.at, epoch: known.epoch });
    problem = told.problem;
    update = problem ? NOTHING : JSON.parse(told.changes);
    if (update.fresh) known.arriving = new Set();
    for (const id of update.removed) {
      moved ||= rows.has(id);
      drop(id);
    }
    for (const object of update.objects) {
      const item = { ...object, peers: object.peersActive };
      known.arriving?.add(item.id);
      const row = rows.get(item.id);
      if (row) renew(row, item);
      else rows.set(item.id, entryOf(item));
      restless ||= Boolean(row) && isLively(view);
      moved ||= !row;
    }
    Object.assign(known, { at: update.at, epoch: update.epoch });
  } while (update.more);
  if (known.arriving) {
    for (const id of [...rows.keys()]) if (!known.arriving.has(id)) drop(id);
    known.arriving = null;
    moved = true;
  }
  if (moved || (restless && Date.now() >= settled)) reorder();
  does.painted(totals(everyItem()));
  const live = new Set(shown.filter((row) => row.view));
  if (rows.has(watched)) live.add(rows.get(watched));
  for (const row of live) {
    if (row.stale && wantsFiles(row)) refreshFiles(row);
    else if (!pictureOf(row.item)) findPicture(row);
  }
  return problem;
}

/* One after another, so that no older answer arrives after a newer one */
let turnOf = Promise.resolve();
export function refresh() {
  const mine = turnOf.then(async () => {
    const problem = await catchUp();
    const trouble = byId('trouble');
    trouble.hidden = !problem;
    trouble.textContent = problem;
    byId('drop').hidden = Boolean(problem);
    document.body.classList.toggle('empty', rows.size === 0 && !problem);
    document.body.classList.toggle('busy-library', rows.size > 0);
  });
  turnOf = mine.catch(() => {});
  return mine;
}
