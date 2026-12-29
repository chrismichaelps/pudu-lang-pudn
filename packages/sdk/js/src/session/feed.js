// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../content/problem.js';

const RETRY_MIN_MS = 250;
const RETRY_MAX_MS = 5000;

async function* eventData(body) {
  const reader = body.pipeThrough(new TextDecoderStream()).getReader();
  let held = '';
  for (let part = await reader.read(); !part.done; part = await reader.read()) {
    held += part.value;
    for (let cut = held.indexOf('\n\n'); cut !== -1; cut = held.indexOf('\n\n')) {
      const data = held.slice(0, cut).split('\n').filter((l) => l.startsWith('data: ')).map((l) => l.slice(6)).join('\n');
      held = held.slice(cut + 2);
      if (data) yield data;
    }
  }
}

/** Follow a session's reports until aborted, joining again after each interruption. */
export async function follow(gateway, signal, { onReport, onDisconnect }) {
  let delay = RETRY_MIN_MS;
  while (!signal.aborted) {
    try {
      const body = await gateway.events(signal);
      delay = RETRY_MIN_MS;
      for await (const data of eventData(body)) onReport(JSON.parse(data));
      throw new PudnError('live updates ended');
    } catch (error) {
      if (signal.aborted) return;
      onDisconnect(error);
    }
    await new Promise((resolve) => setTimeout(resolve, delay));
    delay = Math.min(delay * 2, RETRY_MAX_MS);
  }
}
