// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// How long a place is left alone before it is tried again.

const FIRST_MS = 1000;
const MOST_MS = 60000;
const LATELY_MS = 600000;
const JOIN_FIRST_MS = 500;
const JOIN_MOST_MS = 5000;

/** A source that gave blocks within the last ten minutes is asked again after `soon` at most. */
const RULES = Object.freeze({
  peer: { soon: MOST_MS, elsewhere: FIRST_MS },
  relay: { soon: 2000, elsewhere: 250 }, /* It calls somebody else the next time */
  web: { soon: MOST_MS, elsewhere: FIRST_MS }
});

/** The waits between visits to one source. */
export class Patience {
  #rule;
  #wait = FIRST_MS;
  #selves = 0;
  #gaveAt = -Infinity;

  constructor(kind) { this.#rule = RULES[kind]; }

  /** The source gave a block, so earlier failures no longer count. */
  gave() {
    this.#gaveAt = performance.now();
    this.#wait = FIRST_MS;
    this.#selves = 0;
  }

  /** `lasted` is how long the visit took, and `isSelf` says that it led back here. */
  next({ lasted, isSelf = false }) {
    if (isSelf) return Math.min(this.#rule.elsewhere * 2 ** ++this.#selves, MOST_MS);
    this.#wait = lasted > MOST_MS ? FIRST_MS : Math.min(this.#wait * 2, MOST_MS);
    return performance.now() - this.#gaveAt < LATELY_MS ? Math.min(this.#wait, this.#rule.soon) : this.#wait;
  }
}

/** The waits before joining a relay again. Chance keeps everybody from coming at once. */
export class JoinPatience {
  #wait = JOIN_FIRST_MS;

  next(lasted) {
    if (lasted > JOIN_MOST_MS) this.#wait = JOIN_FIRST_MS;
    const wait = this.#wait;
    this.#wait = Math.min(wait * 2, JOIN_MOST_MS);
    return wait * (1 - Math.random() / 2);
  }
}
