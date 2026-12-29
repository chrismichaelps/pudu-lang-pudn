// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, inks } from './dom.js';

const INKS_MS = 400;

/** A drawing surface as sharp as the screen, with a note that follows the pointer. */
export class Picture {
  #canvas;
  #note = el('div', { className: 'note', hidden: true, role: 'status' });
  #context;
  #describe;
  #ink = null;
  #inkUntil = 0;
  width = 0;
  pointer = null;

  /** `describe(x, y)` gives the lines of the note, or null where there is nothing to say. */
  constructor(label, describe) {
    this.#describe = describe;
    this.#canvas = el('canvas', { role: 'img', 'aria-label': label });
    this.#context = this.#canvas.getContext('2d');
    this.element = el('div', { className: 'picture' }, this.#canvas, this.#note);
    this.#canvas.addEventListener('pointermove', ({ offsetX: x, offsetY: y }) => {
      this.pointer = { x, y };
      this.tell();
    });
    this.#canvas.addEventListener('pointerleave', () => {
      this.pointer = null;
      this.#note.hidden = true;
    });
    /* Reading the width on every frame would make the browser lay the page out each time */
    new ResizeObserver(([{ contentRect }]) => { this.width = contentRect.width; }).observe(this.element);
  }

  get surface() { return this.#canvas; }

  /** Say again what is under the pointer, because it may have moved on. */
  tell() {
    const lines = this.pointer && this.#describe(this.pointer.x, this.pointer.y);
    this.#note.hidden = !lines;
    if (!lines) return;
    this.#note.replaceChildren(...lines.map((text, at) => el(at === 0 ? 'strong' : 'span', { text })));
    const { x, y } = this.pointer;
    const { offsetWidth, offsetHeight } = this.#note;
    this.#note.style.left = `${Math.max(0, x + 14 + offsetWidth > this.width ? x - offsetWidth - 14 : x + 14)}px`;
    this.#note.style.top = `${Math.max(0, y + 14 + offsetHeight > this.#canvas.clientHeight ? y - offsetHeight - 8 : y + 14)}px`;
  }

  get ink() {
    if (performance.now() > this.#inkUntil) {
      const style = inks(this.element);
      this.#ink = new Proxy({}, { get: (held, name) => (held[name] ??= style[name]) });
      this.#inkUntil = performance.now() + INKS_MS;
    }
    return this.#ink;
  }

  /** Clears the surface to this height and hands out what is needed to draw on it. */
  begin(height) {
    const { width } = this;
    const scale = devicePixelRatio || 1;
    const wide = Math.max(1, Math.round(width * scale));
    const high = Math.max(1, Math.round(height * scale));
    if (this.#canvas.width !== wide || this.#canvas.height !== high) {
      Object.assign(this.#canvas, { width: wide, height: high });
      this.#canvas.style.height = `${height}px`;
    }
    this.#context.setTransform(scale, 0, 0, scale, 0, 0);
    this.#context.clearRect(0, 0, width, height);
    this.#context.globalAlpha = 1;
    this.#context.font = '11px system-ui, sans-serif';
    this.#context.textBaseline = 'middle';
    return { context: this.#context, width, height, ink: this.ink, scale };
  }
}

/** Round numbers that divide a range into a few steps. */
export function ticks(most, wanted = 4) {
  const rough = most / wanted;
  const power = 10 ** Math.floor(Math.log10(rough || 1));
  const step = [1, 2, 5, 10].map((times) => times * power).find((size) => size >= rough) ?? power;
  return { step, most: Math.ceil(most / step) * step || step };
}

/** Starts and ends gently; `part` goes from 0 to 1. */
export const ease = (part) => (part < 0.5 ? 2 * part * part : 1 - (2 - 2 * part) ** 2 / 2);

/** Long text with its middle left out, as its end often tells addresses apart. */
export const shorten = (text, most) => (text.length > most ? `${text.slice(0, Math.ceil(most / 2) - 1)}\u2026${text.slice(1 - Math.floor(most / 2))}` : text);
