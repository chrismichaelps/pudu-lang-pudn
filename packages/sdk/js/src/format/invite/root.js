// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { toHex } from '../encoding/hex.js';
import { utf8 } from '../encoding/text.js';

const SALT = 'PUDN-DROP-V1';
const ROUNDS = 600000;

/** The place a code leads to. This is slow on purpose, so that codes cannot be tried one after another. */
export async function placeOf(code) {
  const secret = await crypto.subtle.importKey('raw', utf8(code), 'PBKDF2', false, ['deriveBits']);
  return toHex(await crypto.subtle.deriveBits({ name: 'PBKDF2', hash: 'SHA-256', salt: utf8(SALT), iterations: ROUNDS }, secret, 256));
}
