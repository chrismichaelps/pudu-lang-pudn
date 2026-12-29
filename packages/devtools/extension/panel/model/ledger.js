// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { createChange, recall } from './changes.js';
import { EngineWork } from './engine.js';
import { SessionWork } from './session.js';
import { Work } from './work.js';

const WORKS = { download: Work, share: Work, site: Work, session: SessionWork, engine: EngineWork };

const createWork = (id, { kind, ...facts }, at) => new (Object.hasOwn(WORKS, kind) ? WORKS[kind] : Work)(id, String(kind), facts, at);

/** The works that the reports of one page or app add up to. */
export class Ledger {
  works = new Map();
  now = 0;
  cover = null;
  #ahead = -Infinity;

  /** Take in a batch. One that cannot be read is left out and does not stop the others. */
  add({ events, before, now, cover }) {
    if (cover && Array.isArray(cover.plain)) this.cover = { files: Number(cover.files) || 0, plain: cover.plain.map(String) };
    this.now = Number(now) || 0;
    /* The answer that took least time on its way tells best how far the two clocks are apart */
    this.#ahead = Math.max(this.#ahead, this.now - performance.now());
    const waiting = new Map(Object.entries(before ?? {}));
    for (const entry of events) {
      try {
        this.#take(entry, waiting);
      } catch (error) {
        console.warn('A report could not be read', entry, error);
      }
    }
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
    const recalls = before && work.recallsAt(entry.event);
    if (recalls) waiting.delete(String(entry.work));
    if (recalls && isSession) recall(work, before, entry.at);
    createChange(entry)?.(work);
    if (recalls && !isSession) recall(work, before, entry.at);
  }

  /** The followed clock now, for what is still followed. */
  clock(isLive) { return isLive ? Math.max(this.now, performance.now() + this.#ahead) : this.now; }
}
