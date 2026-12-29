// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { utf8 } from './encoding/text.js';
import { must } from './problem.js';

const MAX_PATH_BYTES = 255;

/** Whether a path is relative, well formed, and unable to leave its folder. */
export function isPortablePath(path) {
  if (typeof path !== 'string' || path === '' || !path.isWellFormed() || path[1] === ':') return false;
  if (utf8(path).length > MAX_PATH_BYTES || /[\u0000-\u001f\u007f\\]/.test(path)) return false;
  return path.split('/').every((part) => part !== '' && part !== '.' && part !== '..');
}

/** A path of one part, as an object's own name must be. */
export function isPortableName(name) {
  return isPortablePath(name) && !name.includes('/');
}

export const lastPart = (path) => path.slice(path.lastIndexOf('/') + 1);

/** Every path is its own file, and none is also a folder of another. */
export function checkPathsDistinct(files) {
  const paths = new Set(files.map((f) => f.path));
  must(paths.size === files.length, 'two files share one path');
  for (const path of paths) {
    for (let cut = path.indexOf('/'); cut !== -1; cut = path.indexOf('/', cut + 1)) {
      must(!paths.has(path.slice(0, cut)), 'a path is both a file and a folder');
    }
  }
}
