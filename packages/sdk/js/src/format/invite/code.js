// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Codes that people read to each other. The last symbol notices any one that is wrong.

import { must } from '../problem.js';

/* Without I, L, O and U, which are easily taken for something else */
const SYMBOLS = '0123456789ABCDEFGHJKMNPQRSTVWXYZ';
const SHORT = 12;
const LONG = 26;
const GROUP = 4;

function checkSymbol(symbols) {
  const sum = [...symbols].reduce((total, symbol, at) => total + (2 * at + 1) * SYMBOLS.indexOf(symbol), 0);
  return SYMBOLS[sum % SYMBOLS.length];
}

/** A new code; one for a place that stays open is longer, because there is more time to guess it. */
export function createCode({ staysOpen = false } = {}) {
  const noise = crypto.getRandomValues(new Uint8Array((staysOpen ? LONG : SHORT) - 1));
  const symbols = Array.from(noise, (byte) => SYMBOLS[byte % SYMBOLS.length]).join('');
  return symbols + checkSymbol(symbols);
}

/** Read a code as people write it: lower case, spaces, dashes and look-alikes are forgiven. */
export function readCode(text) {
  const code = text.toUpperCase().replace(/[\s-]/g, '').replace(/O/g, '0').replace(/[IL]/g, '1');
  const known = (code.length === SHORT || code.length === LONG) && [...code].every((symbol) => SYMBOLS.includes(symbol));
  must(known && checkSymbol(code.slice(0, -1)) === code.at(-1), 'the code is not right; compare it once more');
  return code;
}

/** In groups of four, for people to read. */
export const showCode = (code) => code.match(new RegExp(`.{1,${GROUP}}`, 'g')).join('-');
