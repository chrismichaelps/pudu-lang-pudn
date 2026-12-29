// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** Keeps verified blocks in memory. Another store needs only the same four members. */
export class MemoryStore {
  #blocks = new Map();

  get size() { return this.#blocks.size; }
  has(index) { return this.#blocks.has(index); }
  async read(index) { return this.#blocks.get(index); }
  async write(index, bytes) { this.#blocks.set(index, bytes); }
}
