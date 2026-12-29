// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { DIGEST, sha256Hex } from '../encoding/digest.js';
import { fromUtf8, utf8 } from '../encoding/text.js';
import { FORMAT_VERSION, MAX_DESCRIPTOR_BYTES, OBJECT_ID_PREFIX } from '../limits.js';
import { merkleRoot } from '../merkle.js';
import { isPortableName, isPortablePath, lastPart } from '../path.js';
import { must, PudnFormatError } from '../problem.js';
import { isCount, readBlocks } from './blocks.js';
import { readFiles } from './files.js';
import { verifySignature } from './signature.js';

/**
 * Decode and fully verify a descriptor. `expected` may be a parsed link, whose
 * root and exact descriptor digest are then enforced too.
 */
export async function parseDescriptor(source, expected) {
  const bytes = typeof source === 'string' ? utf8(source) : new Uint8Array(source);
  must(bytes.length <= MAX_DESCRIPTOR_BYTES, 'the descriptor is too large');
  if (expected?.meta) must(await sha256Hex(bytes) === expected.meta, 'the descriptor is not the one this link names');
  let top;
  try {
    top = JSON.parse(fromUtf8(bytes));
  } catch {
    throw new PudnFormatError('the descriptor is not JSON');
  }
  must(top !== null && typeof top === 'object', 'the descriptor is not an object');
  must(top.formatVersion === FORMAT_VERSION && top.protocolVersion === FORMAT_VERSION, 'unsupported version');
  const body = top.manifest ?? top;
  must(typeof body === 'object' && typeof body.merkleRoot === 'string' && DIGEST.test(body.merkleRoot) && isCount(body.totalSize), 'missing root or size');
  must(top.objectId === OBJECT_ID_PREFIX + body.merkleRoot, 'object ID and root disagree');
  if (expected) must(body.merkleRoot === expected.merkleRoot, 'the descriptor is for another object');
  const blocks = readBlocks(body);
  must(await merkleRoot(blocks.map((b) => b.digestHex)) === body.merkleRoot, 'the Merkle root is wrong');
  const files = readFiles(body);
  if (body.name !== undefined) must(top.manifest ? isPortablePath(body.name) : isPortableName(body.name), 'invalid name');
  const plainName = body.name !== undefined && !body.name.includes('/');
  const d = {
    objectId: top.objectId, merkleRoot: body.merkleRoot,
    name: plainName ? body.name : files.length === 1 ? lastPart(files[0].path) : `pudn-${body.merkleRoot.slice(0, 12)}`,
    totalSize: body.totalSize, files, blocks, publisherKey: null
  };
  if (!top.manifest && (top.publisherKeyHex !== undefined || top.signatureHex !== undefined)) {
    d.publisherKey = top.publisherKeyHex;
    const uniform = blocks.every((b, i) => b.length === blocks[0].length || (i + 1 === blocks.length && b.length < blocks[0].length));
    await verifySignature(d, body.blockSize ?? (uniform ? blocks[0].length : 0), top.signatureHex);
  }
  return d;
}
