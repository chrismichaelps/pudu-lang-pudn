// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { must } from '../problem.js';

export async function readBytes(blob, start, end) {
  return new Uint8Array(await blob.slice(start, end).arrayBuffer());
}

/** Read any range that spans the files of one object, joined in descriptor order. */
export async function readSpan(sources, start, end) {
  const out = new Uint8Array(end - start);
  for (const { offset, blob } of sources) {
    const from = Math.max(start, offset);
    const to = Math.min(end, offset + blob.size);
    if (from < to) {
      const part = await readBytes(blob, from - offset, to - offset);
      must(part.length === to - from, 'a file changed while it was being read');
      out.set(part, from - start);
    }
  }
  return out;
}
