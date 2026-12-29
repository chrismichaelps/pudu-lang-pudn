// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const EVERY_MS = 250;
const HIDDEN_MS = 1000;
const MAX_TRIES = 5;
const LOOK_EVERY = 12;
const INSPECTOR = "globalThis[Symbol.for('pudn.inspector')]";

const evaluate = (code) => new Promise((resolve) => {
  chrome.devtools.inspectedWindow.eval(code, (value, problem) => resolve(problem ? null : value));
});

/** The page the developer tools are open for. What it answers is data, whoever wrote the page. */
export class Page {
  #timer = null;
  #stopped = false;
  #since = 0;
  #epoch = '';
  #turn = 0;

  follow(onBatch, onMissing) {
    const turn = async () => {
      if (this.#stopped) return;
      if (this.#turn++ % LOOK_EVERY === 0) void evaluate("document.dispatchEvent(new CustomEvent('pudn-look'))");
      const batch = await evaluate(`${INSPECTOR}?.read(${this.#since}, ${JSON.stringify(this.#epoch)})`);
      if (this.#stopped) return;
      if (Array.isArray(batch?.events)) {
        this.#epoch = String(batch.epoch);
        this.#since = Number(batch.last) || 0;
        onBatch(batch, Boolean(batch.fresh));
      } else {
        this.#epoch = '';
        this.#since = 0;
        onMissing();
      }
      this.#timer = setTimeout(turn, batch?.more ? 0 : document.hidden ? HIDDEN_MS : EVERY_MS);
    };
    void turn();
  }

  /** Everything the page still knows, read anew, so a recording is whole however long this panel was open. */
  async snapshot() {
    for (let tries = 0; tries < MAX_TRIES; tries++) {
      let batch = await evaluate(`${INSPECTOR}?.read(0, '')`);
      if (!batch) break;
      const whole = batch;
      while (batch?.more) {
        batch = await evaluate(`${INSPECTOR}?.read(${Number(batch.last)}, ${JSON.stringify(String(batch.epoch))})`);
        if (!batch || batch.fresh) break;
        for (const entry of batch.events) whole.events.push(entry);
      }
      if (batch && !batch.more && (batch === whole || !batch.fresh)) return { ...whole, now: batch.now };
    }
    throw new Error('The page did not answer.');
  }

  stop() {
    this.#stopped = true;
    clearTimeout(this.#timer);
  }
}
