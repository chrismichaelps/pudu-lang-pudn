// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';
import { sha256Hex } from '../../format/encoding/digest.js';
import { toHex } from '../../format/encoding/hex.js';
import { MAX_BLOCK_BYTES } from '../../format/limits.js';
import { concat } from '../crypto/bytes.js';
import { TAG_BYTES } from '../crypto/aead.js';
import { greet, welcome } from './handshake.js';
import { ByteReader } from './reader.js';

const HEAD_BYTES = 10;
const HANDSHAKE_WAIT_MS = 15000;

/** Counts frames in one direction; a number is never used twice. */
class NonceCounter {
  #next = 0;

  take() {
    const nonce = new Uint8Array(12);
    const view = new DataView(nonce.buffer);
    view.setUint32(4, this.#next >>> 0, true);
    view.setUint32(8, Math.floor(this.#next / 2 ** 32), true);
    this.#next += 1;
    return nonce;
  }
}

/** An encrypted session: whole messages in, whole messages out. */
export class Channel {
  #carrier;
  #reader;
  #keys;
  #aead;
  #sent = new NonceCounter();
  #received = new NonceCounter();

  constructor(carrier, reader, keys, aead) {
    this.#carrier = carrier;
    this.#reader = reader;
    this.#keys = keys;
    this.#aead = aead;
  }

  /** A digest that only the two ends of this very session can work out, the same at both. */
  fingerprint(label, isCaller, ...parts) {
    const [up, down] = isCaller ? [this.#keys.sendKey, this.#keys.receiveKey] : [this.#keys.receiveKey, this.#keys.sendKey];
    return sha256Hex([label, toHex(up), toHex(down), ...parts].join('|'));
  }

  has(capability) { return (this.#keys.caps & capability) !== 0; }

  /** Frames leave in the order of the calls, because sealing does not wait. */
  send(kind, body = new Uint8Array(0)) {
    const aad = new Uint8Array(6);
    aad[0] = kind;
    new DataView(aad.buffer).setUint32(2, body.length);
    const sealed = this.#aead.seal(this.#keys.sendKey, this.#sent.take(), aad, body);
    const size = new Uint8Array(4);
    new DataView(size.buffer).setUint32(0, sealed.length);
    return this.#carrier.write(concat(size, aad, sealed));
  }

  async receive() {
    const head = await this.#reader.take(HEAD_BYTES);
    const view = new DataView(head.buffer);
    const size = view.getUint32(0);
    if (size < TAG_BYTES || size > MAX_BLOCK_BYTES + TAG_BYTES || head[5] !== 0 || view.getUint32(6) !== size - TAG_BYTES) {
      throw new PudnError('the peer sent a malformed frame');
    }
    const sealed = await this.#reader.take(size);
    const body = this.#aead.open(this.#keys.receiveKey, this.#received.take(), head.subarray(4), sealed);
    if (!body) throw new PudnError('a frame was changed on the way');
    return { kind: head[4], body };
  }

  close() { this.#carrier.close(); }
}

async function establish(shake, carrier, root, aead) {
  const reader = new ByteReader(carrier);
  const timer = setTimeout(() => carrier.close(), HANDSHAKE_WAIT_MS);
  try {
    return new Channel(carrier, reader, await shake(carrier, reader, root), aead);
  } catch (error) {
    carrier.close();
    throw error;
  } finally {
    clearTimeout(timer);
  }
}

export const openChannel = (carrier, root, aead) => establish(greet, carrier, root, aead);
export const acceptChannel = (carrier, root, aead) => establish(welcome, carrier, root, aead);
