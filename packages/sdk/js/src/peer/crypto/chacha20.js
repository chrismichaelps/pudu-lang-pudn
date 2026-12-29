// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const SIGMA = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574];

/** ChaCha20 state for one key and nonce (RFC 8439). */
export function chachaState(key, nonce) {
  const state = new Uint32Array(16);
  const k = new DataView(key.buffer, key.byteOffset, 32);
  const n = new DataView(nonce.buffer, nonce.byteOffset, 12);
  state.set(SIGMA);
  for (let i = 0; i < 8; i++) state[4 + i] = k.getUint32(4 * i, true);
  for (let i = 0; i < 3; i++) state[13 + i] = n.getUint32(4 * i, true);
  return state;
}

/** One 64-byte block of key stream, as sixteen words. */
export function chachaBlock(s, counter, out) {
  let a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3], b0 = s[4], b1 = s[5], b2 = s[6], b3 = s[7];
  let c0 = s[8], c1 = s[9], c2 = s[10], c3 = s[11], d0 = counter, d1 = s[13], d2 = s[14], d3 = s[15];
  for (let i = 0; i < 10; i++) {
    a0 = a0 + b0 | 0; d0 ^= a0; d0 = d0 << 16 | d0 >>> 16; c0 = c0 + d0 | 0; b0 ^= c0; b0 = b0 << 12 | b0 >>> 20;
    a0 = a0 + b0 | 0; d0 ^= a0; d0 = d0 << 8 | d0 >>> 24; c0 = c0 + d0 | 0; b0 ^= c0; b0 = b0 << 7 | b0 >>> 25;
    a1 = a1 + b1 | 0; d1 ^= a1; d1 = d1 << 16 | d1 >>> 16; c1 = c1 + d1 | 0; b1 ^= c1; b1 = b1 << 12 | b1 >>> 20;
    a1 = a1 + b1 | 0; d1 ^= a1; d1 = d1 << 8 | d1 >>> 24; c1 = c1 + d1 | 0; b1 ^= c1; b1 = b1 << 7 | b1 >>> 25;
    a2 = a2 + b2 | 0; d2 ^= a2; d2 = d2 << 16 | d2 >>> 16; c2 = c2 + d2 | 0; b2 ^= c2; b2 = b2 << 12 | b2 >>> 20;
    a2 = a2 + b2 | 0; d2 ^= a2; d2 = d2 << 8 | d2 >>> 24; c2 = c2 + d2 | 0; b2 ^= c2; b2 = b2 << 7 | b2 >>> 25;
    a3 = a3 + b3 | 0; d3 ^= a3; d3 = d3 << 16 | d3 >>> 16; c3 = c3 + d3 | 0; b3 ^= c3; b3 = b3 << 12 | b3 >>> 20;
    a3 = a3 + b3 | 0; d3 ^= a3; d3 = d3 << 8 | d3 >>> 24; c3 = c3 + d3 | 0; b3 ^= c3; b3 = b3 << 7 | b3 >>> 25;
    a0 = a0 + b1 | 0; d3 ^= a0; d3 = d3 << 16 | d3 >>> 16; c2 = c2 + d3 | 0; b1 ^= c2; b1 = b1 << 12 | b1 >>> 20;
    a0 = a0 + b1 | 0; d3 ^= a0; d3 = d3 << 8 | d3 >>> 24; c2 = c2 + d3 | 0; b1 ^= c2; b1 = b1 << 7 | b1 >>> 25;
    a1 = a1 + b2 | 0; d0 ^= a1; d0 = d0 << 16 | d0 >>> 16; c3 = c3 + d0 | 0; b2 ^= c3; b2 = b2 << 12 | b2 >>> 20;
    a1 = a1 + b2 | 0; d0 ^= a1; d0 = d0 << 8 | d0 >>> 24; c3 = c3 + d0 | 0; b2 ^= c3; b2 = b2 << 7 | b2 >>> 25;
    a2 = a2 + b3 | 0; d1 ^= a2; d1 = d1 << 16 | d1 >>> 16; c0 = c0 + d1 | 0; b3 ^= c0; b3 = b3 << 12 | b3 >>> 20;
    a2 = a2 + b3 | 0; d1 ^= a2; d1 = d1 << 8 | d1 >>> 24; c0 = c0 + d1 | 0; b3 ^= c0; b3 = b3 << 7 | b3 >>> 25;
    a3 = a3 + b0 | 0; d2 ^= a3; d2 = d2 << 16 | d2 >>> 16; c1 = c1 + d2 | 0; b0 ^= c1; b0 = b0 << 12 | b0 >>> 20;
    a3 = a3 + b0 | 0; d2 ^= a3; d2 = d2 << 8 | d2 >>> 24; c1 = c1 + d2 | 0; b0 ^= c1; b0 = b0 << 7 | b0 >>> 25;
  }
  out[0] = a0 + s[0]; out[1] = a1 + s[1]; out[2] = a2 + s[2]; out[3] = a3 + s[3];
  out[4] = b0 + s[4]; out[5] = b1 + s[5]; out[6] = b2 + s[6]; out[7] = b3 + s[7];
  out[8] = c0 + s[8]; out[9] = c1 + s[9]; out[10] = c2 + s[10]; out[11] = c3 + s[11];
  out[12] = d0 + counter; out[13] = d1 + s[13]; out[14] = d2 + s[14]; out[15] = d3 + s[15];
}

/** Bytes of `input` joined with the key stream from block 1 on. */
export function chachaXor(state, input) {
  const padded = new Uint8Array((input.length + 63) & ~63);
  padded.set(input);
  const words = new DataView(padded.buffer);
  const stream = new Uint32Array(16);
  for (let at = 0, counter = 1; at < input.length; at += 64, counter++) {
    chachaBlock(state, counter, stream);
    for (let i = 0; i < 16; i++) words.setUint32(at + 4 * i, words.getUint32(at + 4 * i, true) ^ stream[i], true);
  }
  return padded.subarray(0, input.length);
}
