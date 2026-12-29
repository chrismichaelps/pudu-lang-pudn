// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// ChaCha20-Poly1305 (RFC 8439) for runtimes whose Web Crypto lacks it.

import { concat, sameBytes } from './bytes.js';
import { chachaBlock, chachaState, chachaXor } from './chacha20.js';
import { poly1305 } from './poly1305.js';

export const TAG_BYTES = 16;

function tagOf(state, aad, sealed) {
  const first = new Uint32Array(16);
  const key = new Uint8Array(32);
  chachaBlock(state, 0, first);
  first.subarray(0, 8).forEach((word, i) => new DataView(key.buffer).setUint32(4 * i, word, true));
  const aadEnd = (aad.length + 15) & ~15;
  const sealedEnd = aadEnd + ((sealed.length + 15) & ~15);
  const message = new Uint8Array(sealedEnd + 16);
  message.set(aad);
  message.set(sealed, aadEnd);
  const lengths = new DataView(message.buffer, sealedEnd);
  lengths.setUint32(0, aad.length, true);
  lengths.setUint32(8, sealed.length, true);
  return poly1305(key, message);
}

export const portableAead = {
  seal(key, nonce, aad, plain) {
    const state = chachaState(key, nonce);
    const sealed = chachaXor(state, plain);
    return concat(sealed, tagOf(state, aad, sealed));
  },

  /** The plain bytes, or null when anything was changed. */
  open(key, nonce, aad, sealed) {
    const state = chachaState(key, nonce);
    const body = sealed.subarray(0, sealed.length - TAG_BYTES);
    return sameBytes(tagOf(state, aad, body), sealed.subarray(-TAG_BYTES)) ? chachaXor(state, body) : null;
  }
};
