// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Meter } from './meter.js';
import { Caller, Source } from './party.js';

const MAX_BLOCKS = 1_000_000;
const MAX_REQUESTS = 20000;

export const BLOCK = Object.freeze({ missing: 0, asked: 1, here: 2 });

/** One download, share, session object or site object, as the reports so far describe it. */
export class Work {
  root = '';
  link = '';
  size = 0;
  signed = null;
  files = [];
  blocks = [];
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
  #open = new Map();

  constructor(id, kind, { root, link, name } = {}, at = 0) {
    this.id = id;
    this.kind = kind;
    this.began = at;
    this.root = String(root ?? '');
    this.link = String(link ?? '');
    this.name = String(name || this.root.slice(0, 12) || 'Unnamed object');
  }

  describe({ name, size, signed, blocks, held, files }) {
    this.isReady = true;
    this.name = String(name || this.name);
    this.size = Number(size) || 0;
    this.signed = signed ? String(signed) : null;
    this.blocks = blocks.slice(0, MAX_BLOCKS).map(Number);
    this.files = files.map(({ path, offset, length }) => ({ path: String(path), offset: Number(offset), length: Number(length) }));
    this.states = new Uint8Array(this.blocks.length);
    this.origins = new Uint32Array(this.blocks.length);
    for (const index of held) this.keep(index, 0);
  }

  keep(index, source) {
    if (!(index in this.states) || this.states[index] === BLOCK.here) return;
    this.states[index] = BLOCK.here;
    this.origins[index] = source;
    this.here += 1;
    this.hereBytes += this.blocks[index];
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

  ask(source, index, at) {
    const request = { source, index, from: at, to: null, bytes: 0, checking: 0, result: 'open' };
    this.#open.set(`${source} ${index}`, request);
    this.requests.push(request);
    if (this.requests.length > MAX_REQUESTS) this.requests.splice(0, MAX_REQUESTS / 4);
    if (this.states[index] === BLOCK.missing) this.states[index] = BLOCK.asked;
    this.source(source).open += 1;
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
    if (this.states[index] === BLOCK.asked && ![...this.sources.keys()].some((other) => this.#open.has(`${other} ${index}`))) this.states[index] = BLOCK.missing;
    return request;
  }

  get connected() { return [...this.sources.values()].filter(({ state }) => state === 'connected').length; }
  get openCount() { return this.#open.size; }
  get isWhole() { return this.isReady && this.here === this.blocks.length; }
  get progress() { return this.size > 0 ? this.hereBytes / this.size : this.isWhole ? 1 : 0; }
  get listeners() { return [...this.callers.values()].filter(({ left }) => !left).length; }

  /** What all sources together sent, wanted or not. */
  sum(field) { return [...this.sources.values()].reduce((sum, source) => sum + source[field], 0); }
}
