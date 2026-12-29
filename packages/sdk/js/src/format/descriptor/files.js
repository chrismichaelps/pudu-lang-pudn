// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { utf8 } from '../encoding/text.js';
import { MAX_FILES } from '../limits.js';
import { createMedia, PLAIN_CONTAINER, PLAIN_TYPE } from '../media/index.js';
import { checkPathsDistinct, isPortablePath } from '../path.js';
import { must } from '../problem.js';
import { isCount } from './blocks.js';

/** Check the file table of an untrusted descriptor and return it. */
export function readFiles(body) {
  if (body.files === undefined) {
    must(isPortablePath(body.name), 'the object needs a portable name');
    return [{ index: 0, path: body.name, offset: 0, length: body.totalSize, ...createMedia() }];
  }
  must(Array.isArray(body.files) && body.files.length > 0 && body.files.length <= MAX_FILES, 'invalid file list');
  let cursor = 0;
  const files = body.files.map((f, i) => {
    must(f !== null && isPortablePath(f.path) && (f.index === undefined || f.index === i) && f.offset === cursor &&
      isCount(f.length), `file ${i} is invalid`);
    cursor += f.length;
    const mimeType = f.mimeType ?? PLAIN_TYPE;
    const container = f.container ?? PLAIN_CONTAINER;
    must(typeof mimeType === 'string' && /^[\x20-\x7e]{0,63}$/.test(mimeType), `file ${i} has an invalid type`);
    must(typeof container === 'string' && utf8(container).length < 16, `file ${i} has an invalid container`);
    return { index: i, path: f.path, offset: f.offset, length: f.length, ...createMedia(f.kind ?? 'unknown', mimeType, container) };
  });
  must(cursor === body.totalSize, 'file lengths do not add up');
  checkPathsDistinct(files);
  return files;
}
