// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const FIRST = 4;
const MOST = 64;
const MOST_BYTES = 32 * 1024 * 1024;
const GAIN = 1.1;

/**
 * How many questions one source may have open. A long line needs many to stay full, so the
 * window doubles while that makes blocks arrive faster, and then stays.
 */
export class Window {
  #most;
  #best = 0;
  #bytes = 0;
  #answers = 0;
  #since;
  #growing = true;

  constructor(blockBytes, now = performance.now()) {
    this.#most = Math.max(FIRST, Math.min(MOST, Math.floor(MOST_BYTES / Math.max(1, blockBytes))));
    this.size = FIRST;
    this.#since = now;
  }

  /** Note one answer; `full` says whether the source had as many questions as allowed. */
  answered(bytes, full, now = performance.now()) {
    this.#bytes += bytes;
    this.#answers += 1;
    if (this.#answers < 2 * this.size) return;
    const speed = this.#bytes / Math.max(1, now - this.#since);
    if (full && this.#growing) {
      this.#growing = speed > this.#best * GAIN && this.size < this.#most;
      if (this.#growing) this.size = Math.min(this.#most, this.size * 2);
    }
    this.#best = Math.max(this.#best, speed);
    this.#bytes = 0;
    this.#answers = 0;
    this.#since = now;
  }
}
