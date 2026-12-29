// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const FIRST = 4;
const FIRST_BYTES = 256 * 1024;
const MOST = 256;
const MOST_BYTES = 32 * 1024 * 1024;
const FORGOTTEN = 1 / 8;

const clamp = (size, least, most) => Math.min(most, Math.max(least, Math.floor(size)));

/**
 * How many questions one source may have open. A line stays full while it holds twice what it
 * carries in the time one answer takes, and a longer queue only delays what a reader asks for
 * next, so the window follows both measures.
 */
export class Window {
  #blockBytes;
  #least;
  #most;
  #best = 0;
  #delay = Infinity;
  #bytes = 0;
  #answers = 0;
  #since;

  constructor(blockBytes, now = performance.now()) {
    this.#blockBytes = Math.max(1, blockBytes);
    this.#most = clamp(MOST_BYTES / this.#blockBytes, FIRST, MOST);
    this.#least = clamp(FIRST_BYTES / this.#blockBytes, FIRST, this.#most);
    this.size = this.#least;
    this.#since = now;
  }

  /** Note one answer and how many milliseconds it took. */
  answered(bytes, waited, now = performance.now()) {
    this.#delay = Math.min(this.#delay, Math.max(1, waited));
    this.#bytes += bytes;
    this.#answers += 1;
    if (this.#answers < this.size) return;
    this.#best = Math.max(this.#bytes / Math.max(1, now - this.#since), this.#best * (1 - FORGOTTEN));
    this.size = clamp(2 * this.#best * this.#delay / this.#blockBytes, this.#least, this.#most);
    this.#bytes = 0;
    this.#answers = 0;
    this.#since = now;
  }
}
