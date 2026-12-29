// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';

/** Takes exact amounts of bytes from chunks of any size. */
export class ByteReader {
  #chunks;
  #held = [];
  #size = 0;

  constructor(chunks) { this.#chunks = chunks[Symbol.asyncIterator](); }

  async take(count) {
    while (this.#size < count) {
      const { done, value } = await this.#chunks.next();
      if (done) throw new PudnError('the peer closed the connection');
      this.#held.push(value);
      this.#size += value.length;
    }
    const out = new Uint8Array(count);
    for (let at = 0; at < count;) {
      const chunk = this.#held[0];
      const part = chunk.subarray(0, count - at);
      out.set(part, at);
      at += part.length;
      if (part.length === chunk.length) this.#held.shift();
      else this.#held[0] = chunk.subarray(part.length);
    }
    this.#size -= count;
    return out;
  }

  /** Everything not taken yet, then what still arrives. */
  async *rest() {
    while (this.#held.length > 0) {
      const chunk = this.#held.shift();
      this.#size -= chunk.length;
      yield chunk;
    }
    yield* { [Symbol.asyncIterator]: () => this.#chunks };
  }
}
