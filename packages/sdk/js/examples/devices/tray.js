// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What is ready to be sent. It stays after a sending, so that several devices can get the same.

import { createDescriptor, removeLocation } from '../../src/format/index.js';
import { element, files, size } from './words.js';

let chosen = [];
let looked = Promise.resolve([]);
let created = null;
let onChosen = null;

function draw() {
  const bytes = chosen.reduce((total, file) => total + file.size, 0);
  const ready = chosen.length > 0 ? `${files(chosen.length)}, ${size(bytes)}` : element('note').value.trim() ? 'Your message' : '';
  element('chosen').textContent = ready ? `${ready} ready. Pick a device to send it.` : 'Pick a device to send it something.';
  element('clear').hidden = !ready;
}

/* One after the other, as each photo is read as a whole */
async function lookForPlaces(list) {
  const without = [];
  for (const file of list) without.push(await removeLocation(file).catch(() => null)); /* Who cannot be read here fails when it is sent */
  return without;
}

export function choose(list) {
  chosen = [...list];
  created = null;
  element('place').hidden = true;
  element('leave-place').checked = true;
  draw();
  const mine = looked = lookForPlaces(chosen);
  void mine.then((without) => {
    const count = without.filter(Boolean).length;
    if (mine !== looked || count === 0) return;
    element('place-words').textContent = `Leave out where ${count === 1 ? '1 file was' : `${count} files were`} taken`;
    element('place').hidden = false;
  });
}

export const isEmpty = () => chosen.length === 0 && !element('note').value.trim();

/** Open the file picker; `then` runs once something was chosen. It has to be called while a tap is handled. */
export function pick(then = null) {
  onChosen = then;
  element('files').value = '';
  element('files').click();
}

/** What a sending takes. Files are read once, however many devices get them. */
export async function gifts() {
  const leavesPlace = element('leave-place').checked;
  created ??= looked.then((without) => Promise.all(chosen.map((file, i) =>
    createDescriptor([{ path: file.name, blob: (leavesPlace && without[i]) || file }]))));
  return { give: await created, note: element('note').value.trim() };
}

element('files').onchange = () => {
  if (element('files').files.length === 0) return;
  choose(element('files').files);
  onChosen?.();
};
element('choose').onclick = () => pick();
element('note').oninput = draw;
element('leave-place').onchange = () => { created = null; };
element('clear').onclick = () => { element('note').value = ''; choose([]); element('choose').focus(); };
draw();
