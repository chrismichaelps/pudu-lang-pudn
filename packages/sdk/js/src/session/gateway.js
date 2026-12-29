// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../content/problem.js';

/** The session's local HTTP interface: one place that knows its address, token and errors. */
export class Gateway {
  #base;
  #headers;

  constructor({ url, token }) {
    this.#base = new URL('/v1', url).href;
    this.#headers = { Authorization: `Bearer ${token}` };
  }

  async request(method, path, body, as = 'json') {
    let reply;
    try {
      reply = await fetch(this.#base + path, {
        method, headers: this.#headers, body: body === undefined ? undefined : JSON.stringify(body)
      });
    } catch (cause) {
      throw new PudnError('the PUDN session is not reachable', { cause });
    }
    if (!reply.ok) {
      const problem = await reply.json().catch(() => ({}));
      throw new PudnError(problem.error ?? `the session answered ${reply.status}`, { status: reply.status, code: problem.code });
    }
    return as === 'text' ? reply.text() : reply.json();
  }

  /** The body of the live event stream. */
  async events(signal) {
    const reply = await fetch(this.#base + '/events', { headers: this.#headers, signal });
    if (!reply.ok) throw new PudnError('live updates were refused', { status: reply.status });
    return reply.body;
  }
}
