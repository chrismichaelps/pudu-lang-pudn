// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Choice } from './choice.js';

const LATE_MS = 5000;

/** Decides which block to ask for next: first what a reader waits for, then what the fewest sources hold. */
export class Schedule {
  #count;
  #held;
  #urgent = new Map();
  #asked = new Map();
  #choice;
  #chance;
  #everything = false;

  constructor(count, held, chance = Math.random) {
    this.#count = count;
    this.#held = held;
    this.#chance = chance;
    this.#choice = new Choice(count);
    for (let index = 0; index < count; index++) if (held.has(index)) this.#choice.take(index);
  }

  want(index) { this.#urgent.set(index, (this.#urgent.get(index) ?? 0) + 1); }

  unwant(index) {
    const left = (this.#urgent.get(index) ?? 0) - 1;
    if (left > 0) this.#urgent.set(index, left);
    else this.#urgent.delete(index);
  }

  /** Says which blocks a source holds, again whenever that changed. */
  meet(source, has) { this.#choice.counts(source, has); }

  part(source) { this.#choice.forgets(source); }

  wantAll() { this.#everything = true; }

  #isFree(index, source, now) {
    if (this.#held.has(index)) return false;
    const asked = this.#asked.get(index);
    return !asked || asked.size === 0 || (!asked.has(source) && asked.size < 2 && now - Math.max(...asked.values()) > LATE_MS);
  }

  /** The next block for this source, or -1. A block another source is late with may be asked twice. */
  next(source, has, now = performance.now()) {
    for (const index of this.#urgent.keys()) {
      if (has(index) && this.#isFree(index, source, now)) return this.#take(index, source, now);
    }
    if (this.#everything) {
      const rarest = this.#choice.rarest(has, this.#chance());
      if (rarest >= 0) return this.#take(rarest, source, now);
      for (const index of this.#asked.keys()) {
        if (has(index) && this.#isFree(index, source, now)) return this.#take(index, source, now);
      }
    }
    return -1;
  }

  #take(index, source, now) {
    if (!this.#asked.has(index)) this.#asked.set(index, new Map());
    this.#asked.get(index).set(source, now);
    this.#choice.take(index);
    return index;
  }

  /** The source answered or failed. */
  release(index, source) {
    const asked = this.#asked.get(index);
    asked?.delete(source);
    if (asked?.size !== 0) return;
    this.#asked.delete(index);
    if (!this.#held.has(index)) this.#choice.put(index);
  }

  get isIdle() { return this.#urgent.size === 0 && !(this.#everything && this.#held.size < this.#count); }

  /** True when this source alone holds a block that is still missing. */
  alone(has) {
    for (let index = 0; index < this.#count; index++) {
      if (has(index) && !this.#held.has(index) && this.#choice.holders(index) === 1) return true;
    }
    return false;
  }
}
