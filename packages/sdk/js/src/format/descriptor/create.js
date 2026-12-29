// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { sha256Hex } from '../encoding/digest.js';
import { compareUtf8, utf8 } from '../encoding/text.js';
import { FORMAT_VERSION, MAX_BLOCK_BYTES, MAX_BLOCKS, MAX_DESCRIPTOR_BYTES, MAX_FILES, OBJECT_ID_PREFIX } from '../limits.js';
import { formatLink } from '../link/format.js';
import { detectMedia } from '../media/index.js';
import { merkleRoot } from '../merkle.js';
import { checkPathsDistinct, isPortableName, isPortablePath, lastPart } from '../path.js';
import { must } from '../problem.js';
import { autoBlockSize } from './blocks.js';
import { readBytes, readSpan } from './span.js';

const READ_BYTES = 4 * 1024 * 1024;
const PROBE_BYTES = 65536;

/**
 * Hash files into a descriptor and its share link, holding only a few blocks in memory.
 * `files` is a list of Blob, File, or `{ path, blob }`.
 */
export async function createDescriptor(files, options = {}) {
  const entries = Array.from(files, (f) => (f.blob ? { path: f.path, blob: f.blob } : { path: f.name, blob: f }));
  must(entries.length > 0 && entries.length <= MAX_FILES, `an object holds 1 to ${MAX_FILES} files`);
  must(entries.every((e) => isPortablePath(e.path)), 'every file needs a portable relative path');
  entries.sort((a, b) => compareUtf8(a.path, b.path));
  const name = options.name ?? (entries.length === 1 ? lastPart(entries[0].path) : undefined);
  must(isPortableName(name), 'the object needs a portable name');

  let totalSize = 0;
  const table = [];
  const sources = [];
  for (const [index, { path, blob }] of entries.entries()) {
    const media = detectMedia(await readBytes(blob, 0, PROBE_BYTES), path);
    table.push({ index, path, offset: totalSize, length: blob.size, ...media });
    sources.push({ offset: totalSize, blob });
    totalSize += blob.size;
  }
  checkPathsDistinct(table);

  const blockSize = options.blockSize ?? autoBlockSize(totalSize);
  must(Number.isInteger(blockSize) && blockSize > 0 && blockSize <= MAX_BLOCK_BYTES, 'invalid block size');
  const blockCount = Math.max(1, Math.ceil(totalSize / blockSize));
  must(blockCount <= MAX_BLOCKS, 'the object needs a larger block size');

  const blocks = [];
  const perRead = Math.max(1, Math.floor(READ_BYTES / blockSize));
  for (let first = 0; first < blockCount; first += perRead) {
    options.signal?.throwIfAborted();
    const start = first * blockSize;
    const bytes = await readSpan(sources, start, Math.min(totalSize, start + perRead * blockSize));
    const jobs = [];
    for (let at = 0; at < bytes.length || (at === 0 && totalSize === 0); at += blockSize) {
      const block = bytes.subarray(at, at + blockSize);
      jobs.push(sha256Hex(block).then((digestHex) => ({
        index: first + at / blockSize, offset: start + at, length: block.length, digestHex
      })));
    }
    blocks.push(...await Promise.all(jobs));
    options.onProgress?.(Math.min(totalSize, start + bytes.length), totalSize);
  }

  const root = await merkleRoot(blocks.map((b) => b.digestHex));
  const objectId = OBJECT_ID_PREFIX + root;
  const descriptor = {
    formatVersion: FORMAT_VERSION, protocolVersion: FORMAT_VERSION, objectId, merkleRoot: root, name,
    totalSize, blockSize, blockCount, files: table, blocks
  };
  const text = JSON.stringify(descriptor) + '\n';
  must(utf8(text).length <= MAX_DESCRIPTOR_BYTES, 'the descriptor is too large');
  const link = formatLink({ merkleRoot: root, meta: await sha256Hex(text), name });
  return { descriptor, text, link, sources };
}
