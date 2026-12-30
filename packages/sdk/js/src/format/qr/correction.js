// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Reed-Solomon bytes over GF(256), which let a camera read a code that is partly covered.

const EXP = new Uint8Array(512);
const LOG = new Uint8Array(256);
for (let i = 0, value = 1; i < 255; i++) {
  EXP[i] = EXP[i + 255] = value;
  LOG[value] = i;
  value = (value << 1) ^ (value > 127 ? 0x11d : 0);
}

const multiply = (a, b) => (a && b ? EXP[LOG[a] + LOG[b]] : 0);

function generator(degree) {
  let terms = [1];
  for (let i = 0; i < degree; i++) {
    const next = [...terms, 0];
    for (let at = 0; at < terms.length; at++) next[at + 1] ^= multiply(terms[at], EXP[i]);
    terms = next;
  }
  return terms.slice(1);
}

function remainder(data, divisor) {
  const rest = new Uint8Array(divisor.length);
  for (const byte of data) {
    const factor = byte ^ rest[0];
    rest.copyWithin(0, 1);
    rest[rest.length - 1] = 0;
    divisor.forEach((term, i) => { rest[i] ^= multiply(term, factor); });
  }
  return rest;
}

/** Cut the data into blocks, correct each, and weave them together. */
export function protect(data, { correction, blocks, raw }) {
  const divisor = generator(correction);
  const long = raw % blocks;
  const short = Math.floor(raw / blocks) - correction;
  const parts = [];
  for (let i = 0, at = 0; i < blocks; i++) {
    const part = data.subarray(at, at += short + (i >= blocks - long ? 1 : 0));
    parts.push({ part, rest: remainder(part, divisor) });
  }
  const out = [];
  for (let i = 0; i <= short; i++) for (const { part } of parts) if (i < part.length) out.push(part[i]);
  for (let i = 0; i < correction; i++) for (const { rest } of parts) out.push(rest[i]);
  return Uint8Array.from(out);
}
