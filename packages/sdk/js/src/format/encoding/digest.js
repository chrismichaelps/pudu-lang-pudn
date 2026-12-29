// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { toHex } from './hex.js';
import { utf8 } from './text.js';

export const DIGEST = /^[0-9a-f]{64}$/;

/** Lowercase hex SHA-256 of bytes or UTF-8 text. */
export async function sha256Hex(data) {
  return toHex(await crypto.subtle.digest('SHA-256', typeof data === 'string' ? utf8(data) : data));
}
