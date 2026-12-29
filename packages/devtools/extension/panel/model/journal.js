// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** The latest changes in order, for readers that each remember how far they came. */
export class Journal {
  #most;
  #first = 0;
  #entries = [];

  constructor(most) { this.#most = most; }

  get end() { return this.#first + this.#entries.length; }

  push(entry) {
    entry.place = this.end;
    this.#entries.push(entry);
    if (this.#entries.length <= this.#most * 1.25) return;
    const old = this.#entries.length - this.#most;
    this.#entries.splice(0, old);
    this.#first += old;
  }

  get oldest() { return this.#entries[0]; }
  get newest() { return this.#entries.at(-1); }

  /** The entry at a place, or undefined when it is gone or has not come. */
  at(place) { return this.#entries[place - this.#first]; }

  /** Whether everything from this place on is still here. */
  reaches(place) { return place >= this.#first; }

  /**
   * The entries later than `from` and not later than `to`, the newest first. Of more than about
   * `most` only every second, fourth, or eighth is given, and always the same ones, so a picture
   * drawn from them does not flicker.
   */
  between(from, to, most) {
    const found = [];
    for (let place = this.#entries.length - 1; place >= 0 && this.#entries[place].at > from; place--) {
      if (this.#entries[place].at <= to) found.push(this.#entries[place]);
    }
    const every = 2 ** Math.max(0, Math.ceil(Math.log2(found.length / most)));
    return every === 1 ? found : found.filter(({ place }) => place % every === 0);
  }
}
