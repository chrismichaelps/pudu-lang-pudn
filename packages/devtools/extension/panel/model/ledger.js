// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { createChange, recall } from './changes.js';
import { SessionWork } from './session.js';
import { Work } from './work.js';

const MAX_EVENTS = 60000;

const WORKS = { download: Work, share: Work, site: Work, session: SessionWork };

const createWork = (id, { kind, ...facts }, at) => new (Object.hasOwn(WORKS, kind) ? WORKS[kind] : Work)(id, String(kind), facts, at);

/** Everything one page reported, and the works those reports add up to. */
export class Ledger {
  works = new Map();
  events = [];
  before = {};
  started = 0;
  now = 0;
  #received = performance.now();

  /** Take in a batch. One that cannot be read is left out and does not stop the others. */
  add({ events, before, now, started }) {
    this.now = Number(now) || 0;
    this.started = Number(started) || 0;
    this.#received = performance.now();
    const waiting = new Map(Object.entries(before ?? {}));
    if (waiting.size > 0) this.before = before;
    for (const entry of events) {
      try {
        this.#take(entry, waiting);
      } catch (error) {
        console.warn('A report could not be read', entry, error);
      }
    }
    for (const entry of events) this.events.push(entry);
    if (this.events.length > MAX_EVENTS) this.events = this.events.filter(({ event }, at) => at > MAX_EVENTS / 4 || /^(begin|source|ready|close)$/.test(event));
  }

  #take(entry, waiting) {
    if (entry.event === 'begin') {
      this.works.set(entry.work, createWork(entry.work, entry.detail, entry.at));
      return;
    }
    const work = this.works.get(entry.work);
    if (!work) return;
    const before = waiting.get(String(entry.work));
    /* Sums are kept by block, so they wait until the blocks are described. A session has none. */
    const isSession = work.kind === 'session';
    const recalls = before && (isSession || entry.event === 'ready');
    if (recalls) waiting.delete(String(entry.work));
    if (recalls && isSession) recall(work, before, entry.at);
    createChange(entry)?.(work);
    if (recalls && !isSession) recall(work, before, entry.at);
  }

  /** The page's clock now, for a page that is still followed. */
  clock(isLive) { return isLive ? this.now + performance.now() - this.#received : this.now; }
}
