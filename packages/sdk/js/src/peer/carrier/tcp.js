// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { once } from 'node:events';
import { connect } from 'node:net';
import { PudnError } from '../../content/problem.js';

/** Carries bytes both ways over TCP. */
class TcpCarrier {
  #socket;
  #drained = null;

  constructor(socket) {
    this.#socket = socket;
    this.remoteHost = socket.remoteAddress;
    socket.on('error', () => socket.destroy());
  }

  async *[Symbol.asyncIterator]() {
    try {
      yield* this.#socket;
    } catch {
      /* A broken connection reads as its end */
    }
  }

  async write(bytes) {
    if (this.#socket.destroyed) throw new PudnError('the connection is closed');
    if (!this.#socket.write(bytes)) await (this.#drained ??= this.#room());
  }

  /** Everyone who waits for room waits for the same event. */
  #room() {
    return new Promise((resolve) => {
      const done = () => {
        this.#socket.off('drain', done).off('close', done);
        this.#drained = null;
        resolve();
      };
      this.#socket.on('drain', done).on('close', done);
    });
  }

  close() { this.#socket.destroy(); }
}

/** Connect to `host:port` or `[ipv6]:port`. */
export async function dialTcp(address, signal) {
  const cut = address.lastIndexOf(':');
  const socket = connect({ host: address.slice(0, cut).replace(/^\[|\]$/g, ''), port: Number(address.slice(cut + 1)), noDelay: true });
  try {
    await once(socket, 'connect', { signal });
  } catch (cause) {
    socket.destroy();
    throw new PudnError(`could not reach ${address}`, { cause });
  }
  return new TcpCarrier(socket);
}
