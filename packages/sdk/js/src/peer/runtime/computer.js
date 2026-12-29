// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { createCipheriv, createDecipheriv } from 'node:crypto';
import { isIP } from 'node:net';
import { dialTcp } from '../carrier/tcp.js';
import { dialWebSocket } from '../carrier/websocket.js';
import { concat } from '../crypto/bytes.js';
import { TAG_BYTES } from '../crypto/aead.js';
import { fetchPublic } from './fetch.js';
import { mayDial } from './scope.js';

const CIPHER = 'chacha20-poly1305';
const LENGTHS = { authTagLength: TAG_BYTES };

const nativeAead = {
  seal(key, nonce, aad, plain) {
    const cipher = createCipheriv(CIPHER, key, nonce, LENGTHS).setAAD(aad, { plaintextLength: plain.length });
    const sealed = cipher.update(plain);
    cipher.final();
    return concat(sealed, cipher.getAuthTag());
  },

  open(key, nonce, aad, sealed) {
    const size = sealed.length - TAG_BYTES;
    const decipher = createDecipheriv(CIPHER, key, nonce, LENGTHS).setAAD(aad, { plaintextLength: size });
    decipher.setAuthTag(sealed.subarray(size));
    try {
      const plain = decipher.update(sealed.subarray(0, size));
      decipher.final();
      return new Uint8Array(plain.buffer, plain.byteOffset, plain.length);
    } catch {
      return null;
    }
  }
};

/** A name on port 443 speaks TLS, as it does for pages. An address in digits has no certificate to check. */
function dialRelay(address, signal) {
  if (/^wss?:\/\//.test(address)) return dialWebSocket(address, signal);
  const secure = address.endsWith(':443') && !isIP(address.slice(0, -4).replace(/^\[|\]$/g, ''));
  return secure ? dialWebSocket(`wss://${address}/`, signal) : dialTcp(address, signal);
}

/** What a program on a computer has to build connections with. */
export const computerRuntime = Object.freeze({
  aead: nativeAead,
  canDial: true,
  mayDial,
  dialPeer: dialTcp,
  dialRelay,
  fetch: fetchPublic
});
