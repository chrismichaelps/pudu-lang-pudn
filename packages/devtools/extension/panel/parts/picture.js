// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, inks } from './dom.js';

/** A drawing surface as sharp as the screen, with a note that follows the pointer. */
export class Picture {
  #canvas;
  #note = el('div', { className: 'note', hidden: true, role: 'status' });
  #context;
  pointer = null;

  /** `describe(x, y)` gives the lines of the note, or null where there is nothing to say. */
  constructor(label, { describe, onChange }) {
    this.#canvas = el('canvas', { role: 'img', 'aria-label': label });
    this.#context = this.#canvas.getContext('2d');
    this.element = el('div', { className: 'picture' }, this.#canvas, this.#note);
    this.#canvas.addEventListener('pointermove', (event) => {
      this.pointer = { x: event.offsetX, y: event.offsetY };
      onChange();
      this.#tell(describe(event.offsetX, event.offsetY));
    });
    this.#canvas.addEventListener('pointerleave', () => {
      this.pointer = null;
      this.#note.hidden = true;
      onChange();
    });
  }

  get surface() { return this.#canvas; }
  get width() { return this.element.clientWidth; }

  #tell(lines) {
    this.#note.hidden = !lines;
    if (!lines) return;
    this.#note.replaceChildren(...lines.map((text, at) => el(at === 0 ? 'strong' : 'span', { text })));
    const { x, y } = this.pointer;
    const { offsetWidth, offsetHeight } = this.#note;
    this.#note.style.left = `${Math.max(0, x + 14 + offsetWidth > this.width ? x - offsetWidth - 14 : x + 14)}px`;
    this.#note.style.top = `${Math.max(0, y + 14 + offsetHeight > this.#canvas.clientHeight ? y - offsetHeight - 8 : y + 14)}px`;
  }

  /** Clears the surface to this height and hands out what is needed to draw on it. */
  begin(height) {
    const { width } = this;
    const scale = devicePixelRatio || 1;
    const wide = Math.max(1, Math.round(width * scale));
    const high = Math.max(1, Math.round(height * scale));
    if (this.#canvas.width !== wide || this.#canvas.height !== high) Object.assign(this.#canvas, { width: wide, height: high });
    this.#canvas.style.height = `${height}px`;
    this.#context.setTransform(scale, 0, 0, scale, 0, 0);
    this.#context.clearRect(0, 0, width, height);
    this.#context.font = '11px system-ui, sans-serif';
    this.#context.textBaseline = 'middle';
    return { context: this.#context, width, height, ink: inks(this.element) };
  }
}

/** Round numbers that divide a range into a few steps. */
export function ticks(most, wanted = 4) {
  const rough = most / wanted;
  const power = 10 ** Math.floor(Math.log10(rough || 1));
  const step = [1, 2, 5, 10].map((times) => times * power).find((size) => size >= rough) ?? power;
  return { step, most: Math.ceil(most / step) * step || step };
}
