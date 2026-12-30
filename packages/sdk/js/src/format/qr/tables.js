// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The sizes of ISO/IEC 18004 for error correction level M, up to version 20.

/** For each version from 1: correction bytes in a block, and blocks. */
const BLOCKS = [
  [10, 1], [16, 1], [26, 1], [18, 2], [24, 2], [16, 4], [18, 4], [22, 4], [22, 5], [26, 5],
  [30, 5], [22, 8], [22, 9], [24, 9], [24, 10], [28, 10], [28, 11], [26, 13], [26, 14], [26, 16]
];

export const MOST_VERSION = BLOCKS.length;

export const sizeOf = (version) => version * 4 + 17;

/** Centers of the small squares, in both directions. */
export function alignments(version) {
  if (version === 1) return [];
  const count = Math.floor(version / 7) + 2;
  const step = Math.ceil((version * 4 + 4) / (count * 2 - 2)) * 2;
  const rest = Array.from({ length: count - 1 }, (_, i) => sizeOf(version) - 7 - i * step);
  return [6, ...rest.reverse()];
}

/** Bytes that a version holds, with what corrects them. */
function rawBytes(version) {
  let modules = (16 * version + 128) * version + 64;
  if (version >= 2) {
    const count = Math.floor(version / 7) + 2;
    modules -= (25 * count - 10) * count - 55;
    if (version >= 7) modules -= 36;
  }
  return Math.floor(modules / 8);
}

export function shapeOf(version) {
  const [correction, blocks] = BLOCKS[version - 1];
  const raw = rawBytes(version);
  return { correction, blocks, raw, data: raw - correction * blocks };
}
