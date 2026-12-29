// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { lastPart } from '../format/path.js';

/** One file of an object. Subclasses say how `open(start, end, signal)` gets verified bytes as a Response. */
export class ContentFile {
  constructor(object, info) {
    this.object = object;
    Object.assign(this, info);
    this.name = lastPart(info.path);
  }

  /** Bytes `start` to `end`, both inclusive. Missing parts download first. */
  async #read({ start = 0, end = this.length - 1, signal } = {}) {
    if (!Number.isSafeInteger(start) || !Number.isSafeInteger(end) || start < 0) throw new RangeError('invalid range');
    if (this.length === 0 || start > end || start >= this.length) return new Response(new Uint8Array(0));
    return this.open(start, Math.min(end, this.length - 1), signal);
  }

  /** Web ReadableStream of verified bytes. */
  async stream(range) { return (await this.#read(range)).body; }

  async arrayBuffer(range) { return (await this.#read(range)).arrayBuffer(); }

  async text(range) { return new TextDecoder().decode(await this.arrayBuffer(range)); }

  async blob(range) { return new Blob([await this.arrayBuffer(range)], { type: this.mimeType }); }

  async *[Symbol.asyncIterator]() {
    const reader = (await this.stream()).getReader();
    try {
      for (let part = await reader.read(); !part.done; part = await reader.read()) yield part.value;
    } finally {
      await reader.cancel().catch(() => {});
    }
  }
}
