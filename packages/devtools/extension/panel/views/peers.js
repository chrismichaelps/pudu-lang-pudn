// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from '../parts/dom.js';
import { bytes, count, delay, orNothing, percent, speed } from '../parts/format.js';
import { Table } from '../parts/table.js';

const ROUTES = { peer: 'Direct', relay: 'Relay', web: 'Web server', kept: 'Kept copy' };
const STATES = {
  known: 'Not tried yet', connecting: 'Connecting', connected: 'Connected', lost: 'Trying again', refused: 'Refused', closed: 'Closed'
};

const TONES = { connected: 'good', connecting: 'busy', lost: 'bad', refused: 'bad' };

function showState(cell, { state }) {
  cell.className = `state ${TONES[state] ?? 'quiet'}`;
  write(cell, STATES[state]);
}

/** Where the blocks come from, and who takes them from here. */
export class Peers {
  #now = 0;
  #work = null;
  #sources = new Table('Sources', [
    { title: 'Address', value: ({ address }) => address, by: ({ address }) => address, wide: true },
    { title: 'Route', value: ({ kind }) => ROUTES[kind] ?? kind },
    { title: 'State', fill: showState, by: ({ state }) => state },
    { title: 'Speed', number: true, value: ({ meter }) => speed(meter.rate(this.#now)), by: ({ meter }) => meter.rate(this.#now) },
    { title: 'Received', number: true, value: ({ meter }) => bytes(meter.total), by: ({ meter }) => meter.total },
    { title: 'Has', number: true, hint: 'The part of the object this source offers', value: ({ has }) => (has === null || !this.#work.blocks.length ? orNothing(null) : percent(Math.min(1, has / this.#work.blocks.length))) },
    { title: 'Answer', number: true, hint: 'The time half of its last answers took', value: (source) => delay(source.delay()), by: (source) => source.delay() ?? Infinity },
    { title: 'Slowest 5%', number: true, hint: 'The time all but the slowest twentieth of its last answers took', value: (source) => delay(source.delay(0.95)) },
    { title: 'Open', number: true, hint: 'Requests under way, and how many may be', value: ({ open, window }) => (window ? `${open} of ${window}` : orNothing(null)) },
    { title: 'Twice', number: true, hint: 'Blocks that another source brought first', value: ({ spare }) => count(spare) },
    { title: 'False', number: true, hint: 'Blocks that did not match their digest', value: ({ forged }) => count(forged) },
    { title: 'Last problem', value: ({ reason }) => orNothing(reason), wide: true }
  ], { empty: 'No source is known.' });

  #callers = new Table('Peers that take blocks from here', [
    { title: 'Peer', value: ({ number }) => `Peer ${number}` },
    { title: 'State', value: ({ left }) => (left ? 'Left' : 'Connected') },
    { title: 'Speed', number: true, value: ({ meter }) => speed(meter.rate(this.#now)), by: ({ meter }) => meter.rate(this.#now) },
    { title: 'Sent', number: true, value: ({ meter }) => bytes(meter.total), by: ({ meter }) => meter.total },
    { title: 'Blocks', number: true, value: ({ blocks }) => count(blocks) }
  ], { empty: 'Nobody takes blocks from here.' });

  #gone = el('p', { className: 'quiet' });
  #session = el('p', { className: 'empty' });
  #lists = el('div', {}, el('h2', { text: 'Receives from' }), this.#sources.element, el('h2', { text: 'Sends to' }), this.#callers.element, this.#gone);

  constructor() { this.element = el('div', { className: 'peers' }, this.#session, this.#lists); }

  show(work, now) {
    this.#now = now;
    this.#work = work;
    const isSession = work.kind === 'session' && work.info !== null;
    this.#session.hidden = !isSession;
    this.#lists.hidden = isSession;
    if (isSession) {
      this.#session.textContent = `The session knows ${count(work.info.peersKnown)} peers and is connected to ${count(work.info.peersActive)}. It does not report them one by one.`;
      return;
    }
    this.#sources.update([...work.sources.values()], ({ number }) => number);
    this.#callers.update([...work.callers.values()].sort((a, b) => a.left - b.left || b.number - a.number), ({ number }) => number);
    this.#gone.hidden = work.gone.count === 0;
    write(this.#gone, `${count(work.gone.count)} earlier peers took ${bytes(work.gone.bytes)} in ${count(work.gone.blocks)} blocks.`);
  }
}
