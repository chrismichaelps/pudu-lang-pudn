// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from './dom.js';

const ROW_PX = 27;
const DRAWN_WHOLE = 120;
const BEYOND = 8;

/** A list a million long costs what fits the window: only rows in view exist. */
export class Table {
  #columns;
  #rows = new Map();
  #data = [];
  #key = null;
  #selected = null;
  #sort = null;
  #heads;
  #body = el('tbody');
  #above = el('tr', { className: 'space', 'aria-hidden': 'true' }, el('td'));
  #below = el('tr', { className: 'space', 'aria-hidden': 'true' }, el('td'));
  #table;
  #empty;
  #onSelect;

  /** Columns have `title`, `value(row)`, and may have `number`, `fill(cell, row)`, `wide`, `code` or `by(row)` to sort by. */
  constructor(label, columns, { onSelect = null, empty = 'Nothing yet.' } = {}) {
    this.#columns = columns;
    this.#onSelect = onSelect;
    this.#empty = el('p', { className: 'empty', text: empty });
    this.#heads = columns.map((column) => this.#head(column));
    this.#table = el('table', { 'aria-label': label }, el('thead', {}, el('tr', {}, ...this.#heads)), this.#body);
    this.element = el('div', { className: 'table' }, this.#table, this.#empty);
    addEventListener('scroll', (event) => event.target.contains?.(this.element) && this.#paint(), { capture: true, passive: true });
  }

  #head(column) {
    const { title, number, hint, by } = column;
    const head = el('th', { scope: 'col', className: number ? 'number' : '', title: hint ?? '' });
    if (by) head.append(el('button', { type: 'button', text: title, on: { click: () => this.#sortBy(column) } }));
    else head.textContent = title;
    return head;
  }

  /* Once from the largest, once from the smallest, and then as before. */
  #sortBy(column) {
    const { by, number } = column;
    const first = number ? -1 : 1;
    const order = this.#sort?.by !== by ? first : this.#sort.order === first ? -first : 0;
    this.#sort = order === 0 ? null : { by, order };
    this.#heads.forEach((head, at) => {
      if (this.#columns[at] === column && order !== 0) head.setAttribute('aria-sort', order < 0 ? 'descending' : 'ascending');
      else head.removeAttribute('aria-sort');
    });
    this.update(this.#data, this.#key, this.#selected);
  }

  #make(key) {
    const cells = this.#columns.map(({ number, wide, code }) => el('td', { className: [number && 'number', wide && 'wide', code && 'code'].filter(Boolean).join(' ') }));
    const row = el('tr', {}, ...cells);
    if (this.#onSelect) {
      row.tabIndex = 0;
      row.addEventListener('click', () => this.#onSelect(key));
      row.addEventListener('keydown', (event) => this.#move(event, key));
    }
    return { row, cells };
  }

  #move(event, key) {
    const by = { ArrowDown: 1, ArrowUp: -1, Enter: 0, ' ': 0 }[event.key];
    if (by === undefined) return;
    event.preventDefault();
    const at = this.#data.findIndex((data) => this.#key(data) === key) + by;
    if (at < 0 || at >= this.#data.length) return;
    const next = this.#key(this.#data[at]);
    this.#onSelect(next);
    this.#rows.get(next)?.row.focus();
    this.#rows.get(next)?.row.scrollIntoView({ block: 'nearest' });
  }

  /** Show these rows. `key(row)` tells them apart. */
  update(rows, key, selected = null) {
    const { by, order } = this.#sort ?? {};
    this.#data = by ? [...rows].sort((a, b) => (by(a) < by(b) ? -order : by(a) > by(b) ? order : 0)) : rows;
    this.#key = key;
    this.#selected = selected;
    this.#table.setAttribute('aria-rowcount', String(rows.length + 1));
    this.#empty.hidden = rows.length > 0;
    this.#paint();
  }

  /** Bring a row into view under the head, and leave the list alone when it is there already. */
  reveal(key) {
    const scroller = this.element.closest('[data-scrolls]');
    const at = this.#data.findIndex((data) => this.#key(data) === key);
    if (!scroller || at < 0) return;
    const top = at * ROW_PX;
    const height = scroller.clientHeight - 2 * ROW_PX;
    if (top < scroller.scrollTop) scroller.scrollTop = top;
    else if (top > scroller.scrollTop + height) scroller.scrollTop = top - height;
  }

  /** The first row in view and the one after the last. */
  #window() {
    const { length } = this.#data;
    if (length <= DRAWN_WHOLE) return [0, length];
    const scroller = this.element.closest('[data-scrolls]') ?? document.documentElement;
    const hidden = scroller.getBoundingClientRect().top - this.#body.getBoundingClientRect().top;
    const first = Math.max(0, Math.min(length - 1, Math.floor(hidden / ROW_PX) - BEYOND));
    return [first, Math.min(length, first + Math.ceil(scroller.clientHeight / ROW_PX) + 2 * BEYOND)];
  }

  #paint() {
    if (!this.#key || !this.element.isConnected) return;
    const [first, end] = this.#window();
    const shown = this.#data.slice(first, end);
    const live = new Set(shown.map(this.#key));
    for (const [id, { row }] of this.#rows) {
      if (live.has(id)) continue;
      row.remove();
      this.#rows.delete(id);
    }
    this.#above.firstChild.style.height = `${first * ROW_PX}px`;
    this.#below.firstChild.style.height = `${(this.#data.length - end) * ROW_PX}px`;
    if (this.#body.firstChild !== this.#above) this.#body.prepend(this.#above);
    shown.forEach((data, at) => {
      const id = this.#key(data);
      if (!this.#rows.has(id)) this.#rows.set(id, this.#make(id));
      const { row, cells } = this.#rows.get(id);
      this.#fill(cells, data);
      if (this.#onSelect) row.setAttribute('aria-selected', String(id === this.#selected));
      row.setAttribute('aria-rowindex', String(first + at + 2));
      if (this.#body.children[at + 1] !== row) this.#body.insertBefore(row, this.#body.children[at + 1] ?? null);
    });
    if (this.#body.lastChild !== this.#below) this.#body.append(this.#below);
  }

  #fill(cells, data) {
    this.#columns.forEach(({ value, fill, wide }, at) => {
      if (fill) {
        fill(cells[at], data);
        return;
      }
      const text = String(value(data));
      write(cells[at], text);
      if (wide && cells[at].title !== text) cells[at].title = text;
    });
  }
}
