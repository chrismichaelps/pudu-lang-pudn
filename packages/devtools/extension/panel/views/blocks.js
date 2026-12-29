// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from '../parts/dom.js';
import { bytes, count } from '../parts/format.js';
import { legend } from '../parts/legend.js';
import { mayMove } from '../parts/motion.js';
import { Picture } from '../parts/picture.js';
import { BLOCK } from '../model/work.js';

const CELL = 12;
const GAP = 2;
const MOST_ROWS = 40;
const GLOW_MS = 900;
const MOST_GLOWING = 400;
const STATES = ['Not here', 'Asked for', 'Here and checked'];

/** Every block of an object as a cell. A large object puts several blocks in one. */
export class Blocks {
  #work = null;
  #now = 0;
  #columns = 0;
  #each = 1;
  #here = new Uint32Array(0);
  #drawn = 0;
  #still = document.createElement('canvas');
  #stillLook = '';
  #picture = new Picture('Map of the blocks', (x, y) => this.#describe(x, y));
  #empty = el('p', { className: 'empty' });
  #count = el('p', { className: 'quiet' });
  #map = el('div', {}, legend(['mark-here', 'Here and checked'], ['mark-asked', 'Asked for'], ['mark-missing', 'Not here']), this.#picture.element, this.#count);

  constructor() { this.element = el('div', { className: 'blocks' }, this.#empty, this.#map); }

  #describe(x, y) {
    const first = (Math.floor(y / CELL) * this.#columns + Math.floor(x / CELL)) * this.#each;
    const { blocks, states, origins, sources } = this.#work;
    if (Math.floor(x / CELL) >= this.#columns || first >= blocks.length) return null;
    const last = Math.min(blocks.length, first + this.#each) - 1;
    if (last > first) return [`Blocks ${count(first)} to ${count(last)}`, `${count(this.#here[first / this.#each])} of ${count(last - first + 1)} here`];
    const origin = states[first] === BLOCK.here && (sources.get(origins[first])?.address ?? 'was here from the start');
    return [`Block ${count(first)}`, `${STATES[states[first]]}, ${bytes(blocks[first])}`, ...(origin ? [origin] : [])];
  }

  show(work, now) {
    this.#now = now;
    const total = work.blocks.length;
    this.#empty.hidden = total > 0;
    this.#map.hidden = total === 0;
    write(this.#empty, work.kind === 'session' ? 'A session reports how many blocks it has, not which.' : 'The blocks are known once the descriptor has arrived.');
    if (total === 0) return;
    write(this.#count, `${count(work.here)} of ${count(total)} blocks are here.${this.#each > 1 ? ` One cell stands for ${count(this.#each)} blocks.` : ''}`);
    this.#picture.tell();
    if (!mayMove()) this.frame(work, now);
  }

  frame(work, now) {
    const total = work.blocks.length;
    const columns = Math.floor(this.#picture.width / CELL);
    if (total === 0 || columns === 0) return;
    const each = Math.max(1, Math.ceil(total / (columns * MOST_ROWS)));
    const height = Math.ceil(Math.ceil(total / each) / columns) * CELL;
    const { context, ink, scale } = this.#picture.begin(height);
    const look = [ink.down, ink.asked, ink.missing, scale, columns, each, total].join(' ');
    if (work !== this.#work || look !== this.#stillLook || !work.changes.reaches(this.#drawn)) {
      Object.assign(this.#still, { width: columns * CELL * scale, height: height * scale });
      this.#work = work;
      this.#columns = columns;
      this.#each = each;
      this.#stillLook = look;
      this.#drawAll(ink, scale);
    } else this.#drawChanges(ink, now);
    context.drawImage(this.#still, 0, 0, columns * CELL, height);
    if (mayMove()) this.#drawGlow(context, ink, now);
  }

  #drawAll(ink, scale) {
    const { states, blocks, changes } = this.#work;
    this.#still.getContext('2d').setTransform(scale, 0, 0, scale, 0, 0);
    this.#here = new Uint32Array(Math.ceil(blocks.length / this.#each));
    for (let index = 0; index < states.length; index++) if (states[index] === BLOCK.here) this.#here[Math.floor(index / this.#each)] += 1;
    for (let cell = 0; cell < this.#here.length; cell++) this.#drawCell(ink, cell);
    this.#drawn = changes.end;
  }

  /* Only what changed since the last picture, so a million blocks cost no more than a hundred. */
  #drawChanges(ink, now) {
    const { changes } = this.#work;
    const cells = new Set();
    for (let change = changes.at(this.#drawn); change && change.at <= now; change = changes.at(this.#drawn)) {
      cells.add(Math.floor(change.index / this.#each));
      this.#drawn += 1;
    }
    for (const cell of cells) {
      const states = this.#work.states.subarray(cell * this.#each, (cell + 1) * this.#each);
      this.#here[cell] = states.reduce((sum, state) => sum + (state === BLOCK.here ? 1 : 0), 0);
      this.#drawCell(ink, cell);
    }
  }

  #drawCell(ink, cell) {
    const context = this.#still.getContext('2d');
    const states = this.#work.states.subarray(cell * this.#each, (cell + 1) * this.#each);
    const part = this.#here[cell] / states.length;
    const [x, y, side] = [cell % this.#columns * CELL, Math.floor(cell / this.#columns) * CELL, CELL - GAP];
    context.clearRect(x, y, CELL, CELL);
    context.save();
    context.beginPath();
    context.roundRect(x, y, side, side, 2.5);
    context.clip();
    context.fillStyle = part < 1 && states.includes(BLOCK.asked) ? ink.asked : ink.missing;
    context.fillRect(x, y, side, side);
    context.fillStyle = ink.down;
    context.fillRect(x, y + side * (1 - part), side, side * part);
    context.restore();
  }

  /* A block that has just come stands out and settles into its place. */
  #drawGlow(context, ink, now) {
    const lit = new Set();
    for (const { at, index } of this.#work.changes.between(now - GLOW_MS, now, MOST_GLOWING)) {
      const cell = Math.floor(index / this.#each);
      if (this.#work.states[index] !== BLOCK.here || lit.has(cell)) continue;
      lit.add(cell);
      const left = (1 - (now - at) / GLOW_MS) ** 2;
      const [x, y] = [cell % this.#columns * CELL + (CELL - GAP) / 2, Math.floor(cell / this.#columns) * CELL + (CELL - GAP) / 2];
      const half = (CELL - GAP) / 2 + 5 * left;
      context.globalAlpha = left * 0.35;
      context.fillStyle = ink.down;
      context.beginPath();
      context.roundRect(x - half, y - half, 2 * half, 2 * half, 5);
      context.fill();
      context.globalAlpha = left * 0.9;
      context.fillStyle = ink.lamp;
      context.beginPath();
      context.roundRect(x - 5, y - 5, 10, 10, 2.5);
      context.fill();
    }
    context.globalAlpha = 1;
  }
}
