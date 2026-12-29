// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';

const MAX_WAITING_BYTES = 64 * 1024 * 1024;
const MAX_UNSENT_BYTES = 1024 * 1024;
const UNSENT_CHECK_MS = 10;

/** Carries bytes both ways over a WebSocket. */
class WebSocketCarrier {
  #socket;
  #chunks = [];
  #waiting = 0;
  #wake = null;
  #ended = false;

  constructor(socket) {
    this.#socket = socket;
    socket.addEventListener('message', ({ data }) => {
      if (!(data instanceof ArrayBuffer) || (this.#waiting += data.byteLength) > MAX_WAITING_BYTES) return this.close();
      this.#chunks.push(new Uint8Array(data));
      this.#wake?.();
    });
    socket.addEventListener('close', () => this.#end());
    socket.addEventListener('error', () => this.#end());
  }

  #end() {
    this.#ended = true;
    this.#wake?.();
  }

  async *[Symbol.asyncIterator]() {
    for (;;) {
      while (this.#chunks.length > 0) {
        const chunk = this.#chunks.shift();
        this.#waiting -= chunk.length;
        yield chunk;
      }
      if (this.#ended) return;
      await new Promise((resolve) => { this.#wake = resolve; });
      this.#wake = null;
    }
  }

  async write(bytes) {
    if (this.#ended) throw new PudnError('the connection is closed');
    this.#socket.send(bytes);
    while (!this.#ended && this.#socket.bufferedAmount > MAX_UNSENT_BYTES) {
      await new Promise((resolve) => setTimeout(resolve, UNSENT_CHECK_MS));
    }
  }

  close() {
    this.#end();
    this.#socket.close();
  }
}

/** Connect to `ws://` or `wss://`. */
export async function dialWebSocket(url, signal) {
  if (typeof WebSocket === 'undefined') throw new PudnError('this runtime has no WebSocket');
  return new Promise((resolve, reject) => {
    const socket = new WebSocket(url);
    const carrier = new WebSocketCarrier(socket);
    const refuse = () => {
      carrier.close();
      reject(new PudnError(`could not reach ${url}`, { cause: signal?.reason }));
    };
    socket.binaryType = 'arraybuffer';
    signal?.addEventListener('abort', refuse, { once: true });
    socket.addEventListener('error', refuse);
    socket.addEventListener('open', () => {
      signal?.removeEventListener('abort', refuse);
      resolve(carrier);
    });
  });
}
