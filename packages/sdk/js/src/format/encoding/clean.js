// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { utf8 } from './text.js';

/* Control characters, and marks that turn the direction of text so that a name looks like another */
const HIDDEN = /[\u0000-\u001f\u007f-\u009f\u200e\u200f\u2028-\u202e\u2066-\u2069]/g;
const HIDDEN_BUT_LINES = /[\u0000-\u0009\u000b-\u001f\u007f-\u009f\u200e\u200f\u2028-\u202e\u2066-\u2069]/g;

/** Text of others, fit to be shown: at most `max` bytes, and never cut inside a letter. */
export function cleanText(text, max, { lines = false } = {}) {
  if (typeof text !== 'string') return '';
  let out = '';
  let size = 0;
  for (const letter of text.toWellFormed().replace(lines ? HIDDEN_BUT_LINES : HIDDEN, '')) {
    size += utf8(letter).length;
    if (size > max) break;
    out += letter;
  }
  return out;
}
