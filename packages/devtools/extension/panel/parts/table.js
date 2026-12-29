// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from './dom.js';

/** A table whose rows keep their place on the screen while the numbers in them change. */
export class Table {
  #columns;
  #rows = new Map();
  #body = el('tbody');
  #empty;
  #onSelect;

  /** Columns have `title`, `value(row)`, and may have `number`, `fill(cell, row)` or `wide`. */
  constructor(label, columns, { onSelect = null, empty = 'Nothing yet.' } = {}) {
    this.#columns = columns;
    this.#onSelect = onSelect;
    this.#empty = el('p', { className: 'empty', text: empty });
    const heads = columns.map(({ title, number, hint }) => el('th', { scope: 'col', text: title, className: number ? 'number' : '', title: hint ?? '' }));
    const table = el('table', { 'aria-label': label }, el('thead', {}, el('tr', {}, ...heads)), this.#body);
    this.element = el('div', { className: 'table' }, table, this.#empty);
  }

  #make(key) {
    const cells = this.#columns.map(({ number, wide }) => el('td', { className: [number && 'number', wide && 'wide'].filter(Boolean).join(' ') }));
    const row = el('tr', {}, ...cells);
    if (this.#onSelect) {
      row.tabIndex = 0;
      row.addEventListener('click', () => this.#onSelect(key));
      row.addEventListener('keydown', (event) => this.#move(event, row, key));
    }
    return { row, cells };
  }

  #move(event, row, key) {
    const next = { ArrowDown: row.nextElementSibling, ArrowUp: row.previousElementSibling }[event.key];
    if (next) {
      next.focus();
      next.click();
    } else if (event.key === 'Enter' || event.key === ' ') this.#onSelect(key);
    else return;
    event.preventDefault();
  }

  /** Show these rows in this order. `key(row)` tells them apart. */
  update(rows, key, selected = null) {
    const live = new Set(rows.map(key));
    for (const [id, { row }] of this.#rows) {
      if (live.has(id)) continue;
      row.remove();
      this.#rows.delete(id);
    }
    rows.forEach((data, at) => {
      const id = key(data);
      if (!this.#rows.has(id)) this.#rows.set(id, this.#make(id));
      const { row, cells } = this.#rows.get(id);
      this.#columns.forEach(({ value, fill }, column) => {
        if (fill) return fill(cells[column], data);
        const text = String(value(data));
        write(cells[column], text);
        if (this.#columns[column].wide && cells[column].title !== text) cells[column].title = text;
        return undefined;
      });
      if (this.#onSelect) row.setAttribute('aria-selected', String(id === selected));
      if (this.#body.children[at] !== row) this.#body.insertBefore(row, this.#body.children[at] ?? null);
    });
    this.#empty.hidden = rows.length > 0;
  }
}
