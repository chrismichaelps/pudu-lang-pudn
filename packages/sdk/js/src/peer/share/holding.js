// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of thing a peer can share: files it made an object of, or an object it is downloading.

import { sha256Hex } from '../../format/encoding/digest.js';
import { utf8 } from '../../format/encoding/text.js';
import { readSpan } from '../../format/descriptor/span.js';

const HOLDINGS = {
  files: ({ descriptor, text, sources }) => ({
    descriptor,
    bytes: utf8(text),
    has: () => true,
    read: (index) => {
      const { offset, length } = descriptor.blocks[index];
      return readSpan(sources, offset, offset + length);
    }
  }),
  download: ({ descriptor, bytes, store }) => ({
    descriptor, bytes, has: (index) => store.has(index), read: (index) => store.read(index)
  })
};

/** Make the view of an object that answers are read from. */
export async function createHolding(kind, options) {
  const { descriptor, bytes, has, read } = HOLDINGS[kind](options);
  const places = new Map(descriptor.blocks.map((b) => [b.digestHex, b.index]));
  return {
    root: descriptor.merkleRoot, meta: await sha256Hex(bytes), bytes, count: descriptor.blocks.length,
    size: descriptor.totalSize, lengths: descriptor.blocks.map(({ length }) => length),
    files: descriptor.files.map(({ path, offset, length }) => ({ path, offset, length })),
    has, read, indexOf: (digest) => places.get(digest)
  };
}
