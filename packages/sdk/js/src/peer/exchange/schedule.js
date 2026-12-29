// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const LATE_MS = 5000;

/** Decides which block to ask for next: first what a reader waits for, then the rest in order. */
export class Schedule {
  #count;
  #held;
  #urgent = new Map();
  #asked = new Map();
  #from = 0;
  #everything = false;

  constructor(count, held) {
    this.#count = count;
    this.#held = held;
  }

  want(index) { this.#urgent.set(index, (this.#urgent.get(index) ?? 0) + 1); }

  unwant(index) {
    const left = (this.#urgent.get(index) ?? 0) - 1;
    if (left > 0) this.#urgent.set(index, left);
    else this.#urgent.delete(index);
  }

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
      while (this.#from < this.#count && this.#held.has(this.#from)) this.#from += 1;
      for (let index = this.#from; index < this.#count; index++) {
        if (has(index) && this.#isFree(index, source, now)) return this.#take(index, source, now);
      }
    }
    return -1;
  }

  #take(index, source, now) {
    if (!this.#asked.has(index)) this.#asked.set(index, new Map());
    this.#asked.get(index).set(source, now);
    return index;
  }

  /** The source answered or failed. */
  release(index, source) {
    const asked = this.#asked.get(index);
    asked?.delete(source);
    if (asked?.size === 0) this.#asked.delete(index);
  }

  get isIdle() { return this.#urgent.size === 0 && !(this.#everything && this.#held.size < this.#count); }
}
