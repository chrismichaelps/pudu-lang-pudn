// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el } from '../parts/dom.js';
import { bytes, count } from '../parts/format.js';
import { legend } from '../parts/legend.js';
import { Picture } from '../parts/picture.js';
import { BLOCK } from '../model/work.js';

const CELL = 12;
const GAP = 2;
const MOST_ROWS = 40;
const STATES = ['Not here', 'Asked for', 'Here and checked'];

/** Every block of an object as a cell. A large object puts several blocks in one. */
export class Blocks {
  #work = null;
  #columns = 1;
  #each = 1;
  #picture = new Picture('Map of the blocks', { describe: (x, y) => this.#describe(x, y), onChange: () => {} });
  #empty = el('p', { className: 'empty' });
  #count = el('p', { className: 'quiet' });
  #map = el('div', {}, legend(['mark-here', 'Here and checked'], ['mark-asked', 'Asked for'], ['mark-missing', 'Not here']), this.#picture.element, this.#count);

  constructor() { this.element = el('div', { className: 'blocks' }, this.#empty, this.#map); }

  #describe(x, y) {
    const first = (Math.floor(y / CELL) * this.#columns + Math.floor(x / CELL)) * this.#each;
    const { blocks, states, origins, sources } = this.#work;
    if (Math.floor(x / CELL) >= this.#columns || first >= blocks.length) return null;
    const last = Math.min(blocks.length, first + this.#each) - 1;
    if (last > first) {
      const here = states.subarray(first, last + 1).filter((state) => state === BLOCK.here).length;
      return [`Blocks ${count(first)} to ${count(last)}`, `${here} of ${last - first + 1} here`];
    }
    const origin = states[first] === BLOCK.here && (sources.get(origins[first])?.address ?? 'was here from the start');
    return [`Block ${count(first)}`, `${STATES[states[first]]}, ${bytes(blocks[first])}`, ...(origin ? [origin] : [])];
  }

  show(work) {
    this.#work = work;
    const total = work.blocks.length;
    this.#empty.hidden = total > 0;
    this.#map.hidden = total === 0;
    this.#empty.textContent = work.info ? 'A session reports how many blocks it has, not which.' : 'The blocks are known once the descriptor has arrived.';
    if (total === 0) return;
    this.#columns = Math.max(1, Math.floor(this.#picture.width / CELL));
    this.#each = Math.max(1, Math.ceil(total / (this.#columns * MOST_ROWS)));
    const cells = Math.ceil(total / this.#each);
    const { context, ink } = this.#picture.begin(Math.ceil(cells / this.#columns) * CELL);
    const [missing, asked, here] = [ink.missing, ink.asked, ink.down];
    for (let cell = 0; cell < cells; cell++) {
      const states = work.states.subarray(cell * this.#each, (cell + 1) * this.#each);
      const part = states.reduce((sum, state) => sum + (state === BLOCK.here ? 1 : 0), 0) / states.length;
      const x = cell % this.#columns * CELL;
      const y = Math.floor(cell / this.#columns) * CELL;
      const side = CELL - GAP;
      context.fillStyle = part < 1 && states.includes(BLOCK.asked) ? asked : missing;
      context.fillRect(x, y, side, side);
      context.fillStyle = here;
      context.fillRect(x, y + side * (1 - part), side, side * part);
    }
    this.#count.textContent = `${count(work.here)} of ${count(total)} blocks are here.${this.#each > 1 ? ` One cell stands for ${this.#each} blocks.` : ''}`;
  }
}
