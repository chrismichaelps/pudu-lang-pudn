// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const LABEL = 'PUDN-MIRROR-V1';
const MOST = 64;

/** Tells when a relay joined a download with itself, because both ends of that connection come here. */
export class Mirror {
  #seen = new Map();

  /** Leaves one end, and resolves to true when the other is here as well. */
  async meet(channel, isCaller) {
    const print = await channel.fingerprint(LABEL, isCaller);
    const met = this.#seen.has(print);
    this.#seen.set(print, met);
    if (this.#seen.size > MOST) this.#seen.delete(this.#seen.keys().next().value);
    return met;
  }

  async met(channel, isCaller) { return this.#seen.get(await channel.fingerprint(LABEL, isCaller)) === true; }
}
