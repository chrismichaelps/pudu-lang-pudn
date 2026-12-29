// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const FORMAT = 'pudn-recording';
const VERSION = 1;

/** What was saved from another panel, given whole. */
export class Recording {
  #batch;

  constructor(text) {
    const saved = JSON.parse(text);
    if (saved?.format !== FORMAT || saved.version !== VERSION || !Array.isArray(saved.events)) throw new Error('This file is not a PUDN recording.');
    this.#batch = { epoch: 'recording', now: Number(saved.now) || 0, started: Number(saved.started) || 0, before: saved.before ?? {}, cover: saved.cover ?? null, events: saved.events };
  }

  follow(onBatch) { onBatch(this.#batch, true); }
  async snapshot() { return this.#batch; }
  stop() {}
}

/** The text of a recording that `Recording` reads. */
export const saveRecording = ({ events, before, now, started, cover }) => JSON.stringify({ format: FORMAT, version: VERSION, started, now, cover, before, events });
