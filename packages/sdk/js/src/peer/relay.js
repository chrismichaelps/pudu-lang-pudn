// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Meeting other peers at a relay, which joins two connections and cannot read them.

import { PudnError } from '../content/problem.js';
import { utf8 } from '../format/encoding/text.js';
import { concat, sameBytes } from './crypto/bytes.js';
import { sha256 } from './crypto/keys.js';
import { bindTo } from './wire/bind.js';
import { ByteReader } from './wire/reader.js';

const MAGIC = utf8('PRL2');
const JOINED = 'O'.charCodeAt(0);
const TICKET_BYTES = 16;
const RECORD_BYTES = 1 + 32 + TICKET_BYTES;
const KEEP_ALIVE_MS = 20000;
const JOIN_WAIT_MS = 12000;

const meetingId = (root) => sha256(utf8(`PUDN-RELAY-V1|${root}`));
const record = (letter, id = new Uint8Array(32)) => concat(utf8(letter), id);

/** Hands on what follows the relay's answer, which the reader may already hold. */
class JoinedCarrier {
  #carrier;
  #reader;

  constructor(carrier, reader) {
    this.#carrier = carrier;
    this.#reader = reader;
  }

  [Symbol.asyncIterator]() { return this.#reader.rest(); }
  write(bytes) { return this.#carrier.write(bytes); }
  close() { this.#carrier.close(); }
}

async function join(dial, role, id, signal) {
  const carrier = await dial(AbortSignal.any([AbortSignal.timeout(JOIN_WAIT_MS), ...(signal ? [signal] : [])]));
  const release = bindTo(signal, carrier);
  const reader = new ByteReader(carrier);
  const timer = setTimeout(() => carrier.close(), JOIN_WAIT_MS);
  try {
    await carrier.write(concat(MAGIC, utf8(role), id));
    if ((await reader.take(1))[0] !== JOINED) throw new PudnError('nobody at this relay has the object');
    return { carrier: new JoinedCarrier(carrier, reader), reader };
  } catch (error) {
    carrier.close();
    throw error;
  } finally {
    release();
    clearTimeout(timer);
  }
}

/** A connection to some peer that offers the object at this relay. */
export async function meet(dial, root, signal) {
  return (await join(dial, 'G', await meetingId(root), signal)).carrier;
}

/** Offer an object at a relay until aborted. Each caller arrives as a connection. */
export async function attend(dial, root, signal, { onOffered, onCaller }) {
  const id = await meetingId(root);
  const { carrier, reader } = await join(dial, 'C', new Uint8Array(32), signal);
  const stop = () => carrier.close();
  const pulse = setInterval(() => carrier.write(record('P')).catch(stop), KEEP_ALIVE_MS);
  signal?.addEventListener('abort', stop, { once: true });
  try {
    await carrier.write(record('+', id));
    onOffered();
    for (;;) {
      const call = await reader.take(RECORD_BYTES);
      if (call[0] === 'D'.charCodeAt(0) && sameBytes(call.subarray(1, 33), id)) {
        const ticket = concat(call.subarray(33), new Uint8Array(32 - TICKET_BYTES));
        join(dial, 'A', ticket, signal).then((caller) => onCaller(caller.carrier), () => {});
      }
    }
  } finally {
    clearInterval(pulse);
    signal?.removeEventListener('abort', stop);
    carrier.close();
  }
}
