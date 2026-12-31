/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Asks which files of a new download are wanted and where they go, before any of it begins. */

import { call, reasonOf } from './bridge.js';
import { fileChooser } from './files.js';
import { itemOf } from './library.js';
import { byId, say } from './pieces.js';

const panel = byId('choose-panel');
const waiting = [];
let id = '';
let asking = false;
const paintFiles = fileChooser(byId('choose-files'), () => itemsChanged());

/* One after another, when several came at once */
export function chooseFor(ids) {
  waiting.push(...ids.filter((each) => each !== id && !waiting.includes(each)));
  next();
}

function next() {
  if (id || document.querySelector('dialog[open]')) return;
  id = waiting.shift() ?? '';
  if (!id) return;
  byId('choose-files').hidden = true;
  byId('choose-folder').textContent = '';
  panel.showModal();
  itemsChanged();
}

export async function itemsChanged() {
  if (!id) {
    if (waiting.length > 0) next();
    return;
  }
  const item = itemOf(id);
  if (!item) {
    panel.close();
    return;
  }
  const known = item.blockCount > 0;
  byId('choose-title').textContent = item.name || 'New download';
  byId('choose-state').hidden = known;
  byId('choose-state').textContent = item.error || 'Looking for somebody who knows what this holds';
  byId('choose-place').disabled = !known;
  if (!known || asking) return;
  asking = true;
  const [files, { folder }] = await Promise.all([call('files', { id }).catch(() => []), call('details', { id }).catch(() => ({ folder: '' }))]);
  asking = false;
  if (id !== item.id || files.length === 0) return;
  byId('choose-folder').textContent = folder;
  paintFiles(item, files);
  byId('choose-files').hidden = false;
}

panel.addEventListener('close', () => {
  id = '';
  setTimeout(next);
});
byId('choose-place').addEventListener('click', () => call('moveTo', { ids: [id] }).catch((problem) => say(reasonOf(problem), true)));
byId('choose-later').addEventListener('click', () => panel.close());
byId('choose-start').addEventListener('click', () => {
  call('resume', { id }).catch((problem) => say(reasonOf(problem), true));
  panel.close();
});
