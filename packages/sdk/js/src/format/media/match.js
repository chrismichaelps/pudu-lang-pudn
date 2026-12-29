// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Tests on the first bytes of a file and its extension.

import { utf8 } from '../encoding/text.js';

export const at = (offset, ...bytes) => (d) => bytes.every((b, i) => d[offset + i] === b);
export const ascii = (offset, text) => at(offset, ...utf8(text));
export const both = (a, b) => (d, ext) => a(d, ext) && b(d, ext);
export const either = (a, b) => (d, ext) => a(d, ext) || b(d, ext);
export const named = (...names) => (_, ext) => names.includes(ext);
