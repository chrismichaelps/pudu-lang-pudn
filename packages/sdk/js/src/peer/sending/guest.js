// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../../content/emitter.js';
import { PudnError } from '../../content/problem.js';

/** The person on the other end. `check` is the same on both screens when nobody sits in between. */
export class Guest extends Emitter {
  #decide = null;

  constructor() {
    super();
    Object.assign(this, { state: 'greeting', name: '', check: '', note: '', items: [], objects: [], movedBytes: 0, error: '' });
  }

  get totalBytes() { return this.items.reduce((total, { bytes }) => total + bytes, 0); }

  /** Called by the conversation with whatever changed. */
  update(facts) {
    Object.assign(this, facts);
    this.emit('change', this);
  }

  /** Called by the conversation; resolves with the options of accept, or null for a no. */
  ask() {
    const answer = new Promise((resolve) => { this.#decide = resolve; });
    this.update({ state: 'asking' });
    return answer;
  }

  #answer(value) {
    if (!this.#decide || this.state !== 'asking') throw new PudnError('nothing is being asked');
    this.#decide(value);
    this.#decide = null;
  }

  /** Say yes. `store` makes the place where an item is kept; memory when it is not given. */
  accept(options = {}) { this.#answer(options); }

  decline() { this.#answer(null); }
}
