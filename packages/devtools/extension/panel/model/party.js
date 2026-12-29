// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Meter } from './meter.js';

const KEPT_TIMES = 200;

const middle = (sorted, part) => sorted[Math.min(sorted.length - 1, Math.floor(sorted.length * part))] ?? null;

/** One place the blocks come from. */
export class Source {
  state = 'known';
  reason = '';
  has = null;
  others = 0;
  window = 0;
  open = 0;
  answers = 0;
  spare = 0;
  forged = 0;
  failed = 0;
  checking = 0;
  meter = new Meter();
  slots = 0;
  #taken = new Set();
  #times = [];

  constructor(number, kind, address) {
    this.number = number;
    this.kind = String(kind);
    this.address = String(address);
  }

  /** A source tells what it has once, but may go on to get more; what it gave, it had. */
  tellHas(has) { this.has = has === null ? null : Math.max(has, this.answers - this.forged); }

  /** The lowest line of the timeline that is free, so requests under way at once lie apart. */
  takeSlot() {
    let slot = 0;
    while (this.#taken.has(slot)) slot += 1;
    this.#taken.add(slot);
    this.slots = Math.max(this.slots, slot + 1);
    return slot;
  }

  freeSlot(slot) { this.#taken.delete(slot); }

  answered(waited) {
    this.#times.push(waited);
    if (this.#times.length > KEPT_TIMES) this.#times.shift();
  }

  /** The time under which `part` of the last answers came, in milliseconds. */
  delay(part = 0.5) { return middle([...this.#times].sort((a, b) => a - b), part); }
}

/** One peer that takes blocks from here. */
export class Caller {
  blocks = 0;
  left = false;
  meter = new Meter();

  constructor(number) { this.number = number; }
}
