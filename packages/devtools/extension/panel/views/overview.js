// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from '../parts/dom.js';
import { bytes, count, delay, orNothing, percent, span, speed } from '../parts/format.js';
import { createStatus } from '../model/status.js';

const nameKind = (work) => (work.kind === 'engine' ? `${work.info?.downloaded ? 'Downloaded' : 'Shared'} by an app` : KINDS[work.kind] ?? work.kind);

const KINDS = {
  download: 'Downloaded by this page', share: 'Shared by this page',
  session: 'Held by a session on a computer', site: 'Published by this site'
};

const secondsLeft = (work, now) => (work.size - work.hereBytes) / work.down.rate(now);
const received = (work) => work.sum('answers');

/* The two places a site's blocks come from, with what each gave. */
const cameFrom = ({ kind, sources }) => (kind === 'site' ? [...sources.values()].filter(({ meter }) => meter.total > 0).map(({ meter, address }) => `${bytes(meter.total)} from ${address}`).join(', ') : null);

const FACTS = [
  ['State', (work) => createStatus(work).name],
  ['Problem', (work) => work.info?.error || null],
  ['Kind', nameKind],
  ['Here', (work) => (work.isReady ? `${bytes(work.hereBytes)} of ${bytes(work.size)}, ${percent(work.progress)}` : 'The descriptor has not arrived')],
  ['Blocks', (work) => (work.isReady ? `${count(work.here)} of ${count(work.info?.blockCount ?? work.blocks.length)}` : null)],
  ['Came from', cameFrom],
  ['Download', (work, now) => speed(work.down.rate(now))],
  ['Upload', (work, now) => speed(work.up.rate(now))],
  ['Time left', (work, now) => (work.isWhole || work.isClosed ? null : span(secondsLeft(work, now)))],
  ['Sent to others', (work) => bytes(work.up.total)],
  ['Received twice', (work) => (received(work) > 0 ? `${count(work.sum('spare'))} of ${count(received(work))} blocks` : null)],
  ['False blocks refused', (work) => (received(work) > 0 ? count(work.sum('forged')) : null)],
  ['Checking', (work) => (received(work) > 0 ? `${delay(work.sum('checking'))} in all, ${delay(work.sum('checking') / received(work))} each block` : null)],
  ['Signed by', (work) => work.signed ?? 'Nobody'],
  ['PUDN object', (work) => work.root && `pudn:obj:v1:sha256-v1:${work.root}`],
  ['Root', (work) => work.root],
  ['Link', (work) => work.link]
];

/** What is known about one object, in words and numbers. */
export class Overview {
  #rows = FACTS.map(([title, read]) => ({ read, value: el('dd'), title: el('dt', { text: title }) }));
  #bar = el('progress', { max: 1, 'aria-label': 'Part of the object that is here' });
  #copy = el('button', { type: 'button', text: 'Copy the link', on: { click: () => this.#take() } });
  #link = '';

  constructor() {
    this.element = el('div', { className: 'overview' }, this.#bar, el('dl', {}, ...this.#rows.map(({ title, value }) => el('div', {}, title, value))), this.#copy);
  }

  /* The panel may not use the clipboard on its own, but a chosen text may be copied. */
  #take() {
    const field = el('textarea', { value: this.#link, className: 'aside' });
    this.element.append(field);
    field.select();
    write(this.#copy, document.execCommand('copy') ? 'Copied' : 'Could not copy');
    field.remove();
    setTimeout(() => write(this.#copy, 'Copy the link'), 1500);
  }

  show(work, now) {
    this.#link = work.link;
    this.#copy.hidden = work.link === '';
    this.#bar.value = work.progress;
    for (const { read, value, title } of this.#rows) {
      const text = read(work, now);
      write(value, orNothing(text));
      title.parentElement.hidden = text === null || text === '';
    }
  }
}
