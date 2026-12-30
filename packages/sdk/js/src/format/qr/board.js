// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The squares of a code: fixed patterns first, then data, then the mask that reads best.

import { alignments, sizeOf } from './tables.js';

const MASKS = [
  (x, y) => (x + y) % 2 === 0,
  (x, y) => y % 2 === 0,
  (x) => x % 3 === 0,
  (x, y) => (x + y) % 3 === 0,
  (x, y) => (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0,
  (x, y) => ((x * y) % 2) + ((x * y) % 3) === 0,
  (x, y) => (((x * y) % 2) + ((x * y) % 3)) % 2 === 0,
  (x, y) => (((x + y) % 2) + ((x * y) % 3)) % 2 === 0
];

function checked(value, bits, divisor) {
  let rest = value;
  for (let i = 0; i < bits; i++) rest = (rest << 1) ^ ((rest >>> (bits - 1)) * divisor);
  return (value << bits) | rest;
}

const bit = (value, i) => ((value >>> i) & 1) === 1;

class Board {
  constructor(version) {
    this.version = version;
    this.size = sizeOf(version);
    this.dark = Array.from({ length: this.size }, () => new Array(this.size).fill(false));
    this.fixed = Array.from({ length: this.size }, () => new Array(this.size).fill(false));
  }

  fix(x, y, dark) {
    if (x < 0 || y < 0 || x >= this.size || y >= this.size) return;
    this.dark[y][x] = dark;
    this.fixed[y][x] = true;
  }

  /** Rings around a center; the ones in `light` are left white. */
  rings(cx, cy, reach, light) {
    for (let dy = -reach; dy <= reach; dy++) {
      for (let dx = -reach; dx <= reach; dx++) this.fix(cx + dx, cy + dy, !light.includes(Math.max(Math.abs(dx), Math.abs(dy))));
    }
  }

  patterns() {
    const last = this.size - 1;
    for (let i = 0; i < this.size; i++) {
      this.fix(6, i, i % 2 === 0);
      this.fix(i, 6, i % 2 === 0);
    }
    for (const [x, y] of [[3, 3], [last - 3, 3], [3, last - 3]]) this.rings(x, y, 4, [2, 4]);
    const centers = alignments(this.version);
    const end = centers.at(-1);
    for (const x of centers) {
      for (const y of centers) {
        const inCorner = (x === 6 && y === 6) || (x === 6 && y === end) || (x === end && y === 6);
        if (!inCorner) this.rings(x, y, 2, [1]);
      }
    }
    this.format(0);
    if (this.version >= 7) {
      const bits = checked(this.version, 12, 0x1f25);
      for (let i = 0; i < 18; i++) {
        const far = this.size - 11 + (i % 3);
        this.fix(far, Math.floor(i / 3), bit(bits, i));
        this.fix(Math.floor(i / 3), far, bit(bits, i));
      }
    }
  }

  /** Level M is written as 0, so only the mask is told. */
  format(mask) {
    const bits = checked(mask, 10, 0x537) ^ 0x5412;
    const last = this.size - 1;
    for (let i = 0; i < 15; i++) {
      const down = i < 6 ? i : i < 8 ? i + 1 : this.size - 15 + i;
      const across = i < 8 ? last - i : i === 8 ? 7 : 14 - i;
      this.fix(8, down, bit(bits, i));
      this.fix(across, 8, bit(bits, i));
    }
    this.fix(8, this.size - 8, true);
  }

  /** Up and down in columns of two, from the right. */
  fill(bytes) {
    let at = 0;
    for (let right = this.size - 1; right > 0; right -= right === 8 ? 3 : 2) {
      const upward = ((right + 1) & 2) === 0;
      for (let step = 0; step < this.size; step++) {
        const y = upward ? this.size - 1 - step : step;
        for (const x of [right, right - 1]) {
          if (this.fixed[y][x]) continue;
          this.dark[y][x] = at < bytes.length * 8 && bit(bytes[at >>> 3], 7 - (at & 7));
          at += 1;
        }
      }
    }
  }

  flip(mask) {
    for (let y = 0; y < this.size; y++) {
      for (let x = 0; x < this.size; x++) if (!this.fixed[y][x] && MASKS[mask](x, y)) this.dark[y][x] = !this.dark[y][x];
    }
  }

  /** How hard this is to read for a camera. */
  penalty() {
    const lines = [...this.dark, ...this.dark.map((_, x) => this.dark.map((row) => row[x]))];
    let total = 0;
    for (const line of lines) {
      const text = line.map(Number).join('');
      for (const run of text.match(/0{5,}|1{5,}/g) ?? []) total += run.length - 2;
      total += 40 * ((text.match(/(?=00001011101)/g) ?? []).length + (text.match(/(?=10111010000)/g) ?? []).length);
    }
    let dark = 0;
    for (let y = 0; y < this.size; y++) {
      for (let x = 0; x < this.size; x++) {
        dark += Number(this.dark[y][x]);
        const same = x > 0 && y > 0 && [this.dark[y - 1][x], this.dark[y][x - 1], this.dark[y - 1][x - 1]].every((one) => one === this.dark[y][x]);
        if (same) total += 3;
      }
    }
    return total + 10 * Math.floor(Math.abs((dark * 20) / this.size ** 2 - 10));
  }
}

/** Rows of squares, true for dark. */
export function draw(version, bytes) {
  const board = new Board(version);
  board.patterns();
  board.fill(bytes);
  const scores = MASKS.map((_, mask) => {
    board.format(mask);
    board.flip(mask);
    const score = board.penalty();
    board.flip(mask);
    return score;
  });
  const best = scores.indexOf(Math.min(...scores));
  board.format(best);
  board.flip(best);
  return board.dark;
}
