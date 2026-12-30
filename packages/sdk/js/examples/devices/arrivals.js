// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What others send here: one question at a time, then a row that fills and offers the files.

import { digits, element, files, make, percent, say, size } from './words.js';

const waiting = [];

function askNext() {
  const guest = waiting[0];
  if (!guest || element('ask').open) return;
  const count = guest.items.reduce((total, item) => total + item.files, 0);
  element('ask-title').textContent = `${guest.name || 'A device'} wants to send you ${count > 0 ? files(count) : 'a message'}`;
  element('ask-note').textContent = guest.note;
  element('ask-items').replaceChildren(...guest.items.map(({ name, bytes }) => make('li', { textContent: `${name}, ${size(bytes)}` })));
  element('ask-check').textContent = digits(guest.check);
  element('ask').showModal();
}

function answer(yes) {
  const guest = waiting[0];
  if (guest?.state === 'asking') {
    if (yes) guest.accept();
    else guest.decline();
  }
  element('ask').close();
}

/** Both a phone's own sheet, which can put a photo in its library, and a plain link. */
async function offer(guest, place) {
  const all = guest.objects.flatMap((object) => object.files);
  const kept = await Promise.all(all.map(async (file) => new File([await file.blob()], file.name, { type: file.mimeType })));
  const rows = kept.map((file) => make('div', {}, make('a', { textContent: `Save ${file.name}`, download: file.name, href: URL.createObjectURL(file) })));
  if (kept.length > 0 && matchMedia('(pointer: coarse)').matches && navigator.canShare?.({ files: kept })) {
    rows.unshift(make('button', { className: 'main', textContent: kept.length === 1 ? 'Save or share' : `Save or share ${kept.length} files`, onclick: () => void navigator.share({ files: kept }).catch(() => {}) }));
  }
  place.append(...rows);
}

function createRow(guest) {
  const title = make('p');
  const bar = make('progress', { max: guest.totalBytes || 1, value: 0 });
  bar.setAttribute('aria-label', `From ${guest.name}`);
  const words = make('p', { className: 'quiet' });
  const row = make('li', {}, title, bar, words);
  const from = guest.name || 'A device';
  const draw = () => {
    bar.value = guest.movedBytes;
    bar.hidden = words.hidden = guest.state === 'delivered' || guest.state === 'failed';
    words.textContent = `${percent(guest)}% of ${size(guest.totalBytes)}`;
    title.textContent = guest.state === 'failed' ? `${from}: ${guest.error || 'This did not work.'}` : [from, guest.note].filter(Boolean).join('\n');
  };
  draw();
  return { row, draw };
}

/** Follow one who sends something, from the question to the files. */
export function receive(guest) {
  let row = null;
  let state = '';
  guest.on('change', () => {
    if (guest.state !== state) {
      const before = state;
      state = guest.state;
      if (state === 'asking') {
        waiting.push(guest);
        askNext();
      } else if (before === 'asking') {
        const wasShown = waiting[0] === guest;
        waiting.splice(waiting.indexOf(guest), 1);
        if (wasShown && element('ask').open) element('ask').close();
        else askNext();
      }
      if ((state === 'waiting' || state === 'moving') && before !== '' && !row) {
        row = createRow(guest);
        element('arrivals').prepend(row.row);
        element('arrived').hidden = false;
        row.row.scrollIntoView({ block: 'center', behavior: 'smooth' });
      }
      if (state === 'delivered') {
        say(`Received from ${guest.name || 'a device'}`);
        void offer(guest, row.row).then(() => row.row.scrollIntoView({ block: 'nearest', behavior: 'smooth' }));
      }
    }
    row?.draw();
  });
}

element('yes').onclick = () => answer(true);
element('no').onclick = () => answer(false);
/* Escape is a no. The next question comes once this one is gone. */
element('ask').addEventListener('cancel', (event) => { event.preventDefault(); answer(false); });
element('ask').addEventListener('close', () => setTimeout(askNext));
