// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../../content/emitter.js';
import { watched } from '../../content/watch.js';
import { attend } from '../relay.js';
import { acceptChannel } from '../wire/channel.js';
import { JoinPatience } from '../exchange/patience.js';
import { createAnswer } from './answers.js';

const MAX_CALLERS = 32;

/** Offers one object at relays, and answers everyone who comes with its link. */
export class Host extends Emitter {
  #holding;
  #runtime;
  #closing = new AbortController();
  #callers = new Set();
  #met = 0;
  #report;
  #offerReport;
  #mirror;

  constructor(holding, runtime, relays, { link, name, report = null, mirror = null } = {}) {
    super();
    this.#mirror = mirror;
    this.#holding = holding;
    this.#runtime = runtime;
    /* What was downloaded and is passed on is one piece of work, and its report goes on */
    this.#report = report ?? watched('share', { link, root: holding.root, name });
    this.#offerReport = report ? null : this.#report;
    this.#offerReport?.('ready', { name, size: holding.size, blocks: holding.lengths, held: holding.lengths.map((_, i) => i).filter((i) => holding.has(i)), files: holding.files });
    /** Resolves once one relay lists the object, and rejects when none could be reached. */
    this.ready = Promise.any(relays.map((relay, at) => new Promise((resolve, reject) => void this.#offer(relay, at + 1, resolve, reject))));
    this.ready.catch(() => {});
  }

  get callers() { return this.#callers.size; }

  async #offer(relay, number, onOffered, onFailed) {
    const { signal } = this.#closing;
    this.#offerReport?.('source', { source: number, kind: 'relay', address: relay });
    const patience = new JoinPatience();
    while (!signal.aborted) {
      let joined = Infinity;
      try {
        this.#offerReport?.('dial', { source: number });
        await attend((s) => this.#runtime.dialRelay(relay, s), this.#holding.root, signal, {
          onOffered: () => {
            joined = performance.now();
            this.#offerReport?.('connect', { source: number });
            onOffered();
          },
          onCaller: (carrier) => void this.#serve(carrier)
        });
      } catch (error) {
        onFailed(error);
        if (!signal.aborted) this.#offerReport?.('lost', { source: number, reason: String(error.message), last: false });
        if (!signal.aborted) this.emit('disconnect', error);
      }
      if (!signal.aborted) await new Promise((resolve) => setTimeout(resolve, patience.next(performance.now() - joined)));
    }
  }

  /** The holding, noting what this caller takes when somebody watches. */
  #seen(caller) {
    if (!this.#report) return this.#holding;
    const read = async (index) => {
      const bytes = await this.#holding.read(index);
      this.#report('sent', { caller, index, bytes: bytes.length });
      return bytes;
    };
    return { ...this.#holding, read };
  }

  async #serve(carrier) {
    if (this.#closing.signal.aborted || this.#callers.size >= MAX_CALLERS) return carrier.close();
    this.#callers.add(carrier);
    const caller = ++this.#met;
    const holding = this.#seen(caller);
    this.#report?.('caller', { caller });
    try {
      const channel = await acceptChannel(carrier, this.#holding.root, this.#runtime.aead);
      if (await this.#mirror?.meet(channel, false)) return;
      for (let answer = createAnswer(await channel.receive()); answer; answer = createAnswer(await channel.receive())) {
        await answer(channel, holding);
      }
    } catch {
      /* A caller that breaks off or breaks the rules only ends its own session */
    } finally {
      this.#callers.delete(carrier);
      this.#report?.('left', { caller });
      carrier.close();
    }
  }

  close() {
    if (!this.#closing.signal.aborted) this.#offerReport?.('close');
    this.#closing.abort();
    for (const carrier of this.#callers) carrier.close();
  }
}
