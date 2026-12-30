// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// An invitation as a picture for the camera of another device.

import { utf8 } from '../encoding/text.js';
import { must } from '../problem.js';
import { draw } from './board.js';
import { protect } from './correction.js';
import { MOST_VERSION, shapeOf } from './tables.js';

const BYTES = 4;
const PADDING = [0xec, 0x11];

function pack(text, version, { data }) {
  const bits = [];
  const put = (value, count) => { for (let i = count - 1; i >= 0; i--) bits.push((value >>> i) & 1); };
  put(BYTES, 4);
  put(text.length, version < 10 ? 8 : 16);
  for (const byte of text) put(byte, 8);
  put(0, Math.min(4, data * 8 - bits.length));
  while (bits.length % 8 > 0) bits.push(0);
  const out = new Uint8Array(data);
  bits.forEach((one, i) => { out[i >>> 3] |= one << (7 - (i & 7)); });
  for (let at = bits.length / 8, i = 0; at < data; at++, i++) out[at] = PADDING[i % 2];
  return out;
}

/** The squares of a QR code for a text, as rows of booleans, true for dark. Leave four light squares around it. */
export function qrSquares(text) {
  const bytes = utf8(text);
  for (let version = 1; version <= MOST_VERSION; version++) {
    const shape = shapeOf(version);
    if (4 + (version < 10 ? 8 : 16) + bytes.length * 8 <= shape.data * 8) return draw(version, protect(pack(bytes, version, shape), shape));
  }
  must(false, 'the text is too long for a picture');
  return [];
}

/** The same as the path of an SVG picture, one unit for each square, with the light edge. */
export function qrPath(text) {
  const rows = qrSquares(text);
  const path = rows.flatMap((row, y) => row.flatMap((dark, x) => (dark ? [`M${x + 4} ${y + 4}h1v1h-1z`] : []))).join('');
  return { size: rows.length + 8, path };
}
