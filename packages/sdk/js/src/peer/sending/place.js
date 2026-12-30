// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Waiting at a meeting place and going to one, whatever is said there.

import { PudnError } from '../../content/problem.js';
import { attend, meet } from '../relay.js';
import { acceptChannel, openChannel } from '../wire/channel.js';
import { Line } from './line.js';

const RETRY_MIN_MS = 1000;
const RETRY_MAX_MS = 8000;

const pause = (ms, signal) => new Promise((resolve) => {
  const done = () => { clearTimeout(timer); signal.removeEventListener('abort', done); resolve(); };
  const timer = setTimeout(done, ms);
  signal.addEventListener('abort', done, { once: true });
});

/** The conversations of one meeting, which end together. */
export class Place {
  #runtime;
  #lines = new Set();

  constructor(runtime) { this.#runtime = runtime; }

  async #with(carrier, shake, root, talk) {
    const line = new Line(await shake(carrier, root, this.#runtime.aead));
    this.#lines.add(line);
    try {
      return await talk(line);
    } finally {
      this.#lines.delete(line);
      line.close();
    }
  }

  /** Wait at every relay until aborted, and return once one of them knows about it. */
  async wait(relays, root, signal, talk) {
    if (relays.length === 0) throw new PudnError('meeting somebody needs a relay');
    const offered = relays.map((relay) => new Promise((resolve, reject) => void this.#attend(relay, root, signal, talk, resolve, reject)));
    try {
      await Promise.any(offered);
    } catch (cause) {
      throw new PudnError('no relay could be reached', { cause });
    }
  }

  async #attend(relay, root, signal, talk, onOffered, onFailed) {
    while (!signal.aborted) {
      try {
        await attend((s) => this.#runtime.dialRelay(relay, s), root, signal, {
          onOffered,
          onCaller: (carrier) => void this.#with(carrier, acceptChannel, root, talk).catch(() => {})
        });
      } catch (error) {
        onFailed(error);
      }
      await pause(RETRY_MIN_MS, signal);
    }
  }

  /** Every way to somebody who waits. */
  waysTo({ peers, relays }) {
    const ways = [
      ...(this.#runtime.canDial ? peers.map((peer) => (signal) => this.#runtime.dialPeer(peer, signal)) : []),
      ...relays.map((relay) => (signal, root) => meet((s) => this.#runtime.dialRelay(relay, s), root, signal))
    ];
    if (ways.length === 0) throw new PudnError('meeting somebody needs a relay');
    return ways;
  }

  /** Go there again and again until aborted, sooner after somebody was there. */
  async visit(ways, root, signal, talk) {
    for (let delay = RETRY_MIN_MS; !signal.aborted; delay = Math.min(delay * 2, RETRY_MAX_MS)) {
      for (const dial of ways) {
        if (signal.aborted) break;
        try {
          const carrier = await dial(signal, root);
          await this.#with(carrier, openChannel, root, (line) => {
            delay = RETRY_MIN_MS / 2;
            return talk(line);
          });
        } catch {
          /* Nobody is there this way, or not yet */
        }
      }
      await pause(delay, signal);
    }
  }

  close() { for (const line of this.#lines) line.close(); }
}
