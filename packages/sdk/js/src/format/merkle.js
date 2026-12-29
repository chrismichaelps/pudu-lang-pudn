// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { sha256Hex } from './encoding/digest.js';

const LEAF_TAG = 'PUDN-LEAF-V1|';
const NODE_TAG = 'PUDN-NODE-V1|';

/** Merkle root over ordered block digests. */
export async function merkleRoot(digests) {
  let level = await Promise.all(digests.map((d) => sha256Hex('\x00' + LEAF_TAG + d)));
  if (level.length === 0) return sha256Hex('PUDN-EMPTY-V1');
  while (level.length > 1) {
    const above = [];
    for (let i = 0; i < level.length; i += 2) {
      above.push(i + 1 < level.length ? sha256Hex('\x01' + NODE_TAG + level[i] + '|' + level[i + 1]) : level[i]);
    }
    level = await Promise.all(above);
  }
  return level[0];
}
