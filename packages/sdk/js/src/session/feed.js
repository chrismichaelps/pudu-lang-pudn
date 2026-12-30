// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../content/problem.js';

const RETRY_MIN_MS = 250;
const RETRY_MAX_MS = 5000;

const fieldOf = (lines, name) => lines.filter((line) => line.startsWith(`${name}: `)).map((line) => line.slice(name.length + 2)).join('\n');

async function* eventsIn(body) {
  const reader = body.pipeThrough(new TextDecoderStream()).getReader();
  let held = '';
  for (let part = await reader.read(); !part.done; part = await reader.read()) {
    held += part.value;
    for (let cut = held.indexOf('\n\n'); cut !== -1; cut = held.indexOf('\n\n')) {
      const lines = held.slice(0, cut).split('\n');
      held = held.slice(cut + 2);
      const data = fieldOf(lines, 'data');
      if (data) yield { name: fieldOf(lines, 'event'), data };
    }
  }
}

/** Follow a session's reports until aborted, joining again after each interruption. `readers` holds one for each name; others are ignored. */
export async function follow(gateway, signal, { readers, onDisconnect }) {
  let delay = RETRY_MIN_MS;
  while (!signal.aborted) {
    try {
      const body = await gateway.events(signal);
      delay = RETRY_MIN_MS;
      for await (const { name, data } of eventsIn(body)) if (Object.hasOwn(readers, name)) readers[name](JSON.parse(data));
      throw new PudnError('live updates ended');
    } catch (error) {
      if (signal.aborted) return;
      onDisconnect(error);
    }
    await new Promise((resolve) => setTimeout(resolve, delay));
    delay = Math.min(delay * 2, RETRY_MAX_MS);
  }
}
