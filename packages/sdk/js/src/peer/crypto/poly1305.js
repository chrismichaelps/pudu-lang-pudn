// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const LIMBS = 10;
const LIMB_BITS = 13;
const LIMB_MASK = 0x1fff;

/** Read a little-endian number into 13-bit limbs, whose products stay exact in a double. */
function toLimbs(bytes, at, count, out, top) {
  let held = 0;
  let bits = 0;
  let limb = 0;
  for (let i = 0; i < count; i++) {
    held |= bytes[at + i] << bits;
    bits += 8;
    while (bits >= LIMB_BITS) {
      out[limb++] = held & LIMB_MASK;
      held >>>= LIMB_BITS;
      bits -= LIMB_BITS;
    }
  }
  if (limb < LIMBS) out[limb++] = held;
  while (limb < LIMBS) out[limb++] = 0;
  if (top) out[(8 * count) / LIMB_BITS | 0] += 1 << ((8 * count) % LIMB_BITS);
}

/** Poly1305 over whole 16-byte blocks (RFC 8439), as the AEAD construction pads them. */
export function poly1305(key, message) {
  const r = new Float64Array(LIMBS);
  const h = new Float64Array(LIMBS);
  const m = new Float64Array(LIMBS);
  const sum = new Float64Array(LIMBS);
  const clamped = key.slice(0, 16);
  for (const i of [3, 7, 11, 15]) clamped[i] &= 15;
  for (const i of [4, 8, 12]) clamped[i] &= 252;
  toLimbs(clamped, 0, 16, r, false);
  for (let at = 0; at < message.length; at += 16) {
    toLimbs(message, at, 16, m, true);
    for (let i = 0; i < LIMBS; i++) h[i] += m[i];
    for (let i = 0; i < LIMBS; i++) {
      let low = 0;
      let high = 0;
      for (let j = 0; j <= i; j++) low += h[j] * r[i - j];
      for (let j = i + 1; j < LIMBS; j++) high += h[j] * r[LIMBS + i - j];
      sum[i] = low + 5 * high; /* 2^130 is 5 here */
    }
    let carry = 0;
    for (let i = 0; i < LIMBS; i++) {
      const value = sum[i] + carry;
      carry = Math.floor(value / 8192);
      h[i] = value - carry * 8192;
    }
    h[0] += carry * 5;
    carry = Math.floor(h[0] / 8192);
    h[0] -= carry * 8192;
    h[1] += carry;
  }
  let total = 0n;
  let pad = 0n;
  for (let i = LIMBS - 1; i >= 0; i--) total = (total << 13n) + BigInt(h[i]);
  for (let i = 15; i >= 0; i--) pad = pad << 8n | BigInt(key[16 + i]);
  total = total % ((1n << 130n) - 5n) + pad;
  return Uint8Array.from({ length: 16 }, (_, i) => Number(total >> BigInt(8 * i) & 255n));
}
