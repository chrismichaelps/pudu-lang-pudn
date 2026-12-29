// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Journal } from './journal.js';
import { Meter } from './meter.js';
import { Caller, Source } from './party.js';

const MAX_BLOCKS = 1_000_000;
const MAX_REQUESTS = 20000;
const MAX_CHANGES = 20000;
const MAX_WAITS = 4000;
const MAX_LEFT = 500;

const clean = (number) => Math.max(0, Number(number) || 0);

/** Writes out pairs of a value and how often it follows itself. */
function spread(runs, List, most) {
  const count = runs.reduce((sum, [, times]) => sum + clean(times), 0);
  const list = new List(Math.min(count, most));
  let at = 0;
  for (const [value, times] of runs) {
    list.fill(clean(value), at, at + clean(times));
    at += clean(times);
  }
  return list;
}

export const BLOCK = Object.freeze({ missing: 0, asked: 1, here: 2 });

/** One download, share or other object, as the reports so far describe it. */
export class Work {
  root = '';
  link = '';
  size = 0;
  signed = null;
  files = [];
  blocks = new Uint32Array(0);
  states = new Uint8Array(0);
  origins = new Uint32Array(0);
  here = 0;
  hereBytes = 0;
  sources = new Map();
  callers = new Map();
  requests = [];
  waits = [];
  isReady = false;
  isClosed = false;
  info = null;
  down = new Meter();
  up = new Meter();
  longest = 0;
  changes = new Journal(MAX_CHANGES);
  flows = new Journal(MAX_CHANGES);
  gone = { count: 0, blocks: 0, bytes: 0 };
  #open = new Map();
  #askers = new Map();

  constructor(id, kind, { root, link, name } = {}, at = 0) {
    this.id = id;
    this.kind = kind;
    this.began = at;
    this.root = String(root ?? '');
    this.link = String(link ?? '');
    this.name = String(name || this.root.slice(0, 12) || 'Unnamed object');
  }

  describe({ name, size, signed, blocks, held, files, root, link }) {
    this.isReady = true;
    this.name = String(name || this.name);
    this.root ||= String(root ?? '');
    this.link ||= String(link ?? '');
    this.size = Number(size) || 0;
    this.here = 0;
    this.hereBytes = 0;
    this.signed = signed ? String(signed) : null;
    this.blocks = spread(blocks, Uint32Array, MAX_BLOCKS);
    this.files = files.map(({ path, offset, length }) => ({ path: String(path), offset: Number(offset), length: Number(length) }));
    this.states = new Uint8Array(this.blocks.length);
    this.origins = new Uint32Array(this.blocks.length);
    for (const [first, times] of held) for (let index = first; index < first + times && index < this.blocks.length; index++) this.keep(index, 0);
  }

  /** Whether sums from before can be taken in with this report. */
  recallsAt(event) { return event === 'ready'; }

  /** Take in who brought each block, as runs of source numbers with 0 for a block that is not here. */
  recall(origins) {
    spread(origins, Uint32Array, MAX_BLOCKS).forEach((source, index) => source > 0 && this.keep(index, source));
  }

  keep(index, source, at = 0) {
    if (!(index in this.states) || this.states[index] === BLOCK.here) return;
    this.states[index] = BLOCK.here;
    this.origins[index] = source;
    this.here += 1;
    this.hereBytes += this.blocks[index];
    if (at > 0) this.changes.push({ at, index });
  }

  /** A block that was here and turned out damaged is asked for again. */
  drop(index, at) {
    if (this.states[index] !== BLOCK.here) return;
    this.states[index] = BLOCK.missing;
    this.origins[index] = 0;
    this.here -= 1;
    this.hereBytes -= this.blocks[index];
    this.changes.push({ at, index });
  }

  source(number) {
    if (!this.sources.has(number)) this.sources.set(number, new Source(number, 'peer', 'unknown'));
    return this.sources.get(number);
  }

  addSource(number, kind, address) { Object.assign(this.source(number), { kind: String(kind), address: String(address) }); }

  caller(number) {
    if (!this.callers.has(number)) this.callers.set(number, new Caller(number));
    return this.callers.get(number);
  }

  /** Peers that left are kept for a while, and then only their sums. */
  leave(number) {
    this.caller(number).left = true;
    if (this.callers.size <= MAX_LEFT) return;
    const old = [...this.callers.values()].find(({ left }) => left);
    this.callers.delete(old.number);
    this.gone.count += 1;
    this.gone.blocks += old.blocks;
    this.gone.bytes += old.meter.total;
  }

  ask(source, index, at) {
    const slot = this.source(source).takeSlot();
    const request = { source, index, slot, from: at, to: null, bytes: 0, checking: 0, result: 'open' };
    this.#open.set(`${source} ${index}`, request);
    this.requests.push(request);
    if (this.requests.length > MAX_REQUESTS) this.requests.splice(0, MAX_REQUESTS / 4);
    this.#askers.set(index, (this.#askers.get(index) ?? 0) + 1);
    if (this.states[index] === BLOCK.missing) {
      this.states[index] = BLOCK.asked;
      this.changes.push({ at, index });
    }
    this.source(source).open += 1;
  }

  wait(index, from, to) {
    this.waits.push({ index, from, to });
    if (this.waits.length > MAX_WAITS) this.waits.splice(0, MAX_WAITS / 4);
  }

  /** Ends a request; null when its start was not seen. */
  settle(source, index, at, result, { bytes = 0, checking = 0 } = {}) {
    const key = `${source} ${index}`;
    const request = this.#open.get(key);
    if (!request) return null;
    this.#open.delete(key);
    Object.assign(request, { to: at, bytes, checking, result });
    const place = this.source(source);
    place.open = Math.max(0, place.open - 1);
    place.freeSlot(request.slot);
    this.longest = Math.max(this.longest, at - request.from);
    const askers = this.#askers.get(index) - 1;
    if (askers > 0) this.#askers.set(index, askers);
    else this.#askers.delete(index);
    if (this.states[index] === BLOCK.asked && askers === 0 && result !== 'kept') {
      this.states[index] = BLOCK.missing;
      this.changes.push({ at, index });
    }
    return request;
  }

  /** The requests that touch a time, found without reading all of them. */
  requestsIn(from, to) {
    const { requests } = this;
    let low = 0;
    let high = requests.length;
    /* None that ended lasted longer than the longest, so earlier ones are over, or still open */
    while (low < high) {
      const middle = (low + high) >> 1;
      if (requests[middle].from < from - this.longest) low = middle + 1;
      else high = middle;
    }
    const found = [...this.#open.values()].filter((request) => request.from < from - this.longest);
    for (let place = low; place < requests.length && requests[place].from <= to; place++) {
      if ((requests[place].to ?? Infinity) >= from) found.push(requests[place]);
    }
    return found;
  }

  get connected() { return [...this.sources.values()].filter(({ state }) => state === 'connected').length; }
  /** Whether each request for a block is reported. */
  get asks() { return this.kind === 'download'; }
  get openCount() { return this.#open.size; }
  get isWhole() { return this.isReady && this.here === this.blocks.length; }
  get progress() { return this.size > 0 ? this.hereBytes / this.size : this.isWhole ? 1 : 0; }
  get listeners() { return [...this.callers.values()].filter(({ left }) => !left).length; }

  /** What all sources together sent, wanted or not. */
  sum(field) { return [...this.sources.values()].reduce((sum, source) => sum + source[field], 0); }
}
