// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What is ready to be sent. It stays after a sending, so that several devices can get the same.

import { createDescriptor, removeLocation } from '../../src/format/index.js';
import { element, files, size } from './words.js';

let chosen = [];
let looked = Promise.resolve([]);
let told = null;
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
  const seen = [];
  for (const file of list) {
    seen.push(await removeLocation(file).then((without) => ({ file, without, isKnown: true }), () => ({ file, without: null, isKnown: false })));
  }
  return seen;
}

export function choose(list) {
  chosen = [...list];
  created = null;
  element('place').hidden = element('unknown').hidden = true;
  element('leave-place').checked = true;
  draw();
  const mine = looked = lookForPlaces(chosen);
  void mine.then((seen) => {
    if (mine !== looked) return;
    const count = seen.filter(({ without }) => without).length;
    const unknown = seen.filter(({ isKnown }) => !isKnown).length;
    element('place-words').textContent = `Leave out where ${count === 1 ? '1 file was' : `${count} files were`} taken`;
    element('place').hidden = count === 0;
    element('unknown').textContent = `${files(unknown)} may tell where ${unknown === 1 ? 'it was' : 'they were'} taken. This could not be checked. Pick a device to send anyway.`;
    element('unknown').hidden = unknown === 0;
    told = mine;
  });
}

/**
 * Whether what is chosen may go now. What could not be checked goes only with a tap that came after
 * the page said so, so this is asked at the moment of the tap.
 */
export async function mayGo() {
  const mine = looked;
  const wasTold = told === mine;
  return (await mine).every(({ isKnown }) => isKnown || wasTold) && mine === looked;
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
  const note = element('note').value.trim();
  created ??= looked.then((seen) => Promise.all(seen.map(({ file, without }) =>
    createDescriptor([{ path: file.name, blob: (leavesPlace && without) || file }]))));
  return { give: await created, note };
}

element('files').onchange = () => {
  if (element('files').files.length === 0) return;
  choose(element('files').files);
  const then = onChosen;
  then?.();
};
element('choose').onclick = () => pick();
element('note').oninput = draw;
element('leave-place').onchange = () => { created = null; };
element('clear').onclick = () => { element('note').value = ''; choose([]); element('choose').focus(); };
draw();
