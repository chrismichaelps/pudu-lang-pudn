// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What is ready to be sent. It stays after a sending, so that several devices can get the same.

import { createDescriptor } from '../../src/format/index.js';
import { element, files, size } from './words.js';

let chosen = [];
let created = null;
let onChosen = null;

function draw() {
  const bytes = chosen.reduce((total, file) => total + file.size, 0);
  const ready = chosen.length > 0 ? `${files(chosen.length)}, ${size(bytes)}` : element('note').value.trim() ? 'Your message' : '';
  element('chosen').textContent = ready ? `${ready} ready. Pick a device to send it.` : 'Pick a device to send it something.';
  element('clear').hidden = !ready;
}

export function choose(list) {
  chosen = [...list];
  created = null;
  draw();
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
  created ??= Promise.all(chosen.map((file) => createDescriptor([{ path: file.name, blob: file }])));
  return { give: await created, note: element('note').value.trim() };
}

element('files').onchange = () => {
  if (element('files').files.length === 0) return;
  choose(element('files').files);
  onChosen?.();
};
element('choose').onclick = () => pick();
element('note').oninput = draw;
element('clear').onclick = () => { element('note').value = ''; choose([]); element('choose').focus(); };
draw();
