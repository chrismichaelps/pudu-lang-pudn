// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { DIGEST } from '../encoding/digest.js';
import { DEFAULT_BLOCK_BYTES, MAX_BLOCK_BYTES, MAX_BLOCKS } from '../limits.js';
import { must } from '../problem.js';

const AUTO_BLOCK_TARGET = 8192;

/** Block size used for an object of this many bytes. */
export function autoBlockSize(totalBytes) {
  let size = DEFAULT_BLOCK_BYTES;
  while (size < MAX_BLOCK_BYTES && Math.floor(totalBytes / size) >= AUTO_BLOCK_TARGET) size *= 2;
  return size;
}

export function isCount(value) {
  return Number.isSafeInteger(value) && value >= 0;
}

/** Check the block list of an untrusted descriptor and return it. */
export function readBlocks(body) {
  must(Array.isArray(body.blocks) && body.blocks.length > 0 && body.blocks.length <= MAX_BLOCKS, 'invalid block list');
  let cursor = 0;
  const count = body.blocks.length;
  for (const [i, b] of body.blocks.entries()) {
    must(b !== null && b.index === i && b.offset === cursor && isCount(b.length) && b.length <= MAX_BLOCK_BYTES &&
      (b.length > 0 || count === 1) && DIGEST.test(b.digestHex), `block ${i} is invalid`);
    cursor += b.length;
  }
  must(cursor === body.totalSize, 'block lengths do not add up');
  must(body.blockCount === undefined || body.blockCount === count, 'wrong block count');
  if (body.blockSize !== undefined) {
    const size = body.blockSize;
    must(isCount(size) && size > 0 && size <= MAX_BLOCK_BYTES, 'invalid block size');
    must(body.blocks.every((b, i) => (i + 1 < count ? b.length === size : b.length <= size)), 'blocks are not uniform');
  }
  return body.blocks;
}
