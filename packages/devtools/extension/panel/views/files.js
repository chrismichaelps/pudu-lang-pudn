// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { bytes, percent } from '../parts/format.js';
import { BLOCK } from '../model/work.js';
import { Table } from '../parts/table.js';

/** How many bytes of the file lie in blocks that are here. */
function hereOf(work, starts, { offset, length }) {
  let low = 0;
  let high = starts.length - 1;
  while (low < high) {
    const middle = (low + high + 1) >> 1;
    if (starts[middle] <= offset) low = middle;
    else high = middle - 1;
  }
  let sum = 0;
  for (let index = low; index < starts.length && starts[index] < offset + length; index++) {
    if (work.states[index] !== BLOCK.here) continue;
    sum += Math.min(offset + length, starts[index] + work.blocks[index]) - Math.max(offset, starts[index]);
  }
  return sum;
}

const MOST = 1000;

/** The files of an object, and how much of each is here. */
export class Files {
  #table = new Table('Files', [
    { title: 'Path', value: ({ path }) => path, wide: true },
    { title: 'Size', number: true, value: ({ length }) => bytes(length) },
    { title: 'Here', number: true, value: ({ here, length }) => percent(length > 0 ? here / length : 1) }
  ], { empty: 'The files are not known.' });

  constructor() { this.element = this.#table.element; }

  show(work) {
    let at = 0;
    const starts = work.blocks.map((length) => (at += length) - length);
    this.#table.update(work.files.slice(0, MOST).map((file) => ({ ...file, here: hereOf(work, starts, file) })), ({ path }) => path);
  }
}
