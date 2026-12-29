/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The library: one wide row for each item. */

import { call, copy, reasonOf } from './bridge.js';
import { baseName, bytes, facts, inViewingOrder, playlist, share, tone } from './format.js';
import { icon } from './icons.js';
import { ask, byId, iconButton, make, menuFrom, openMenu, say, setIcon } from './pieces.js';
import { find, pictureOf } from './posters.js';

const STOPPED = new Set(['paused', 'error']);
const rows = new Map();
let play = () => {};
let watch = () => {};

export const itemOf = (id) => rows.get(id)?.item ?? null;
export const filesOf = (id) => rows.get(id)?.files ?? [];
export function onPlay(handler) { play = handler; }
export function onWatch(handler) { watch = handler; }

async function attempt(work, done = '') {
  try {
    await work();
    if (done) say(done);
  } catch (problem) {
    say(reasonOf(problem), true);
  }
}

export function copyLink(item) {
  if (item.link) attempt(() => copy(item.link), 'Link copied. Send it to anyone who has PUDN.');
}

async function removeItem(item) {
  const choices = item.downloaded
    ? [{ label: 'Remove', value: 'keep' }, { label: 'Remove and delete file', value: 'delete', danger: true }]
    : [{ label: 'Stop sharing', value: 'keep', danger: true }];
  const text = item.downloaded ? 'You can keep the downloaded file on this computer.' : 'Your file stays where it is. People with the link can no longer get it from you.';
  const answer = await ask(item.downloaded ? `Remove “${item.name}”?` : `Stop sharing “${item.name}”?`, text, choices);
  if (answer) attempt(() => call('remove', { id: item.id, deleteData: answer === 'delete' }));
}

function entriesFor(item) {
  const target = { id: item.id };
  const paused = item.state === 'paused';
  return [
    item.link && { label: 'Copy link', icon: 'link', run: () => copyLink(item) },
    item.link && { label: 'Save .pudn file…', icon: 'file', run: () => attempt(() => call('saveDescriptor', target)) },
    { label: 'Watch blocks', icon: 'pulse', run: () => watch(item) },
    { label: 'Show in folder', icon: 'folder', run: () => attempt(() => call('reveal', target)) },
    null,
    item.state === 'error'
      ? { label: 'Try again', icon: 'retry', run: () => attempt(() => call('resume', target)) }
      : { label: paused ? 'Resume' : 'Pause', icon: paused ? 'play' : 'pause', run: () => attempt(() => call(paused ? 'resume' : 'pause', target)) },
    { label: item.downloaded ? 'Remove…' : 'Stop sharing…', icon: 'trash', danger: true, run: () => removeItem(item) },
  ].filter((entry) => entry !== undefined && entry !== '' && entry !== false);
}

/* The box says whether the item may move data; an error unchecks it until it is tried again */
export const isOn = (item) => !STOPPED.has(item.state);
export const turn = (item, on) => call(on ? 'resume' : 'pause', { id: item.id });

export async function turnAll(on) {
  const wanted = [...rows.values()].map((row) => row.item).filter((item) => isOn(item) !== on);
  for (const item of wanted) await attempt(() => turn(item, on));
  if (wanted.length === 0) say(on ? 'Everything is already on.' : 'Everything is already paused.');
}

function build(id) {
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
  const acts = make('div', 'acts');
  const link = iconButton('link', 'Copy link', 'act');
  const more = iconButton('more', 'More', 'act');
  const start = iconButton('play', 'Play', 'act play');
  const close = iconButton('close', 'Remove', 'act');
  const list = make('ul', 'files');
  const handle = make('button', 'handle');
  power.type = 'checkbox';
  meter.append(make('i'));
  more.setAttribute('aria-haspopup', 'menu');
  handle.type = 'button';
  line.append(power, word, meter, details);
  words.append(name, line);
  acts.append(link, more, start, close);
  face.append(words, acts);
  root.append(art, face, list, handle);
  const row = { id, root, face, art, name, power, word, meter, details, link, more, start, close, list, handle, item: null, files: [], open: false, seen: '' };
  const expand = () => {
    if (row.files.length === 0) return;
    row.open = !row.open;
    paint(row);
  };

  power.addEventListener('change', () => attempt(() => turn(row.item, power.checked)));
  link.addEventListener('click', () => copyLink(row.item));
  more.addEventListener('click', () => menuFrom(more, entriesFor(row.item)));
  start.addEventListener('click', () => play(row.item, playlist(row.files)[0]));
  close.addEventListener('click', () => removeItem(row.item));
  handle.addEventListener('click', expand);
  root.addEventListener('contextmenu', (event) => {
    event.preventDefault();
    openMenu(entriesFor(row.item), event.clientX, event.clientY);
  });
  face.addEventListener('click', (event) => {
    if (!event.target.closest('button, input')) expand();
  });
  root.addEventListener('pointerenter', () => glow(row.item));
  return row;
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
  const run = () => (media ? play(item, file) : attempt(() => call('openFile', { id: item.id, index: file.index })));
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
  if (item.downloaded && row.files.length > 1) line.append(chooser(row, file));
  return line;
}

/* Leaves a file out of the download, or takes it back in */
function chooser(row, file) {
  const button = iconButton(file.selected ? 'close' : 'plus', `${file.selected ? 'Skip' : 'Download'} ${baseName(file.path)}`);
  button.addEventListener('click', () => {
    const wanted = row.files.filter((other) => (other.index === file.index ? !file.selected : other.selected)).map((other) => other.index);
    if (wanted.length === 0) say('Keep at least one file, or remove the item.');
    else attempt(() => call('select', { id: row.id, indexes: wanted.length === row.files.length ? [] : wanted }));
  });
  return button;
}

function paintLine(row) {
  const item = row.item;
  const failed = item.state === 'error';
  const { word, part, percent, details } = facts(item);
  row.power.checked = isOn(item);
  row.power.setAttribute('aria-label', item.downloaded && share(item) < 1 ? `Download ${item.name}` : `Share ${item.name}`);
  row.power.title = failed ? 'Try again' : isOn(item) ? 'Pause' : 'Resume';
  row.word.textContent = failed ? item.error || 'Something went wrong' : word;
  row.word.classList.toggle('bad', failed);
  row.meter.hidden = part === null || failed;
  row.meter.firstChild.style.transform = `scaleX(${part ?? 0})`;
  const count = item.fileCount > 1 ? [`${item.fileCount} files`] : [];
  row.details.replaceChildren(...(failed ? [] : [percent, ...details, ...count].filter(Boolean)).map((text) => make('span', '', text)));
}

function paint(row) {
  const { item, files } = row;
  const first = playlist(files)[0];
  const picture = pictureOf(item);
  row.name.textContent = item.name || 'Getting details';
  row.name.title = item.name;
  paintLine(row);
  row.art.style.setProperty('--tone', tone(item.objectId));
  row.art.style.backgroundImage = picture ? `url("${picture}")` : '';
  if (!picture) row.art.innerHTML = icon(first ? first.kind : files.length > 1 ? 'folder' : 'file');
  else row.art.replaceChildren();
  row.link.hidden = !item.link;
  row.start.disabled = !first || item.state === 'error';
  row.start.hidden = files.length > 0 && !first;
  setIcon(row.start, 'play', first ? `Play ${item.name}` : 'Not ready to play yet');
  row.close.title = item.downloaded ? 'Remove' : 'Stop sharing';
  row.root.classList.toggle('open', row.open);
  row.root.classList.toggle('off', !isOn(item));
  row.handle.hidden = files.length === 0;
  row.handle.setAttribute('aria-expanded', String(row.open));
  row.handle.setAttribute('aria-label', row.open ? 'Hide files' : 'Show files');
  row.list.hidden = !row.open;
  if (row.open) row.list.replaceChildren(...inViewingOrder(files).map((file) => fileLine(row, file)));
}

async function refreshFiles(row) {
  const files = await call('files', { id: row.id }).catch(() => []);
  const seen = JSON.stringify(files);
  if (seen !== row.filesSeen) {
    row.filesSeen = seen;
    row.files = files;
    paint(row);
  }
  find(row.item, files, () => paint(row));
}

export async function refresh() {
  const library = await call('library');
  const trouble = byId('trouble');
  trouble.hidden = !library.problem;
  trouble.textContent = library.problem;
  byId('drop').hidden = Boolean(library.problem);
  const present = new Set(library.items.map((item) => item.id));
  for (const [id, row] of rows) {
    if (!present.has(id)) {
      row.root.remove();
      rows.delete(id);
    }
  }
  for (const item of library.items) {
    const row = rows.get(item.id) ?? build(item.id);
    const seen = JSON.stringify(item);
    const fresh = !rows.has(item.id);
    const changed = row.seen !== seen;
    rows.set(item.id, row);
    row.item = item;
    row.seen = seen;
    if (fresh) byId('rows').prepend(row.root);
    if (changed) paint(row);
    if (item.blockCount > 0 && (changed || row.files.length === 0 || !pictureOf(item))) refreshFiles(row);
  }
  document.body.classList.toggle('empty', rows.size === 0 && !library.problem);
  document.body.classList.toggle('busy-library', rows.size > 0);
  return library.items;
}
