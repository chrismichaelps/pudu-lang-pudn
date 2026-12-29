// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../../content/emitter.js';
import { attend } from '../relay.js';
import { acceptChannel } from '../wire/channel.js';
import { createAnswer } from './answers.js';

const MAX_CALLERS = 32;
const RETRY_MS = 5000;

/** Offers one object at relays, and answers everyone who comes with its link. */
export class Host extends Emitter {
  #holding;
  #runtime;
  #closing = new AbortController();
  #callers = new Set();

  constructor(holding, runtime, relays) {
    super();
    this.#holding = holding;
    this.#runtime = runtime;
    /** Resolves once one relay lists the object, and rejects when none could be reached. */
    this.ready = Promise.any(relays.map((relay) => new Promise((resolve, reject) => void this.#offer(relay, resolve, reject))));
    this.ready.catch(() => {});
  }

  get callers() { return this.#callers.size; }

  async #offer(relay, onOffered, onFailed) {
    const { signal } = this.#closing;
    while (!signal.aborted) {
      try {
        await attend((s) => this.#runtime.dialRelay(relay, s), this.#holding.root, signal, {
          onOffered, onCaller: (carrier) => void this.#serve(carrier)
        });
      } catch (error) {
        onFailed(error);
        if (!signal.aborted) this.emit('disconnect', error);
      }
      if (!signal.aborted) await new Promise((resolve) => setTimeout(resolve, RETRY_MS));
    }
  }

  async #serve(carrier) {
    if (this.#closing.signal.aborted || this.#callers.size >= MAX_CALLERS) return carrier.close();
    this.#callers.add(carrier);
    try {
      const channel = await acceptChannel(carrier, this.#holding.root, this.#runtime.aead);
      for (let answer = createAnswer(await channel.receive()); answer; answer = createAnswer(await channel.receive())) {
        await answer(channel, this.#holding);
      }
    } catch {
      /* A caller that breaks off or breaks the rules only ends its own session */
    } finally {
      this.#callers.delete(carrier);
      carrier.close();
    }
  }

  close() {
    this.#closing.abort();
    for (const carrier of this.#callers) carrier.close();
  }
}
