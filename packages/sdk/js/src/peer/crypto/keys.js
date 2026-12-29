// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { utf8 } from '../../format/encoding/text.js';
import { PudnError } from '../../content/problem.js';

const { subtle } = globalThis.crypto;

export const sha256 = async (bytes) => new Uint8Array(await subtle.digest('SHA-256', bytes));

export async function hmac(key, message) {
  const held = await subtle.importKey('raw', key, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
  return new Uint8Array(await subtle.sign('HMAC', held, message));
}

/** HKDF-SHA256 with one block of output. */
export async function deriveKey(salt, secret, label) {
  const held = await subtle.importKey('raw', secret, 'HKDF', false, ['deriveBits']);
  return new Uint8Array(await subtle.deriveBits({ name: 'HKDF', hash: 'SHA-256', salt, info: utf8(label) }, held, 256));
}

/** A key pair for one connection. */
export async function createKeyPair() {
  const pair = await subtle.generateKey('X25519', false, ['deriveBits']).catch((cause) => {
    throw new PudnError('this runtime cannot make X25519 keys', { cause });
  });
  return { privateKey: pair.privateKey, publicKey: new Uint8Array(await subtle.exportKey('raw', pair.publicKey)) };
}

export async function agree(privateKey, theirs) {
  const key = await subtle.importKey('raw', theirs, 'X25519', false, []);
  const secret = new Uint8Array(await subtle.deriveBits({ name: 'X25519', public: key }, privateKey, 256));
  if (secret.every((b) => b === 0)) throw new PudnError('the other side sent an unusable key');
  return secret;
}
