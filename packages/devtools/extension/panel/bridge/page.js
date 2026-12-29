// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const EVERY_MS = 250;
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
        const isNew = batch.epoch !== this.#epoch;
        this.#epoch = String(batch.epoch);
        this.#since = Number(batch.last) || 0;
        onBatch(batch, isNew);
      } else {
        this.#epoch = '';
        this.#since = 0;
        onMissing();
      }
      this.#timer = setTimeout(turn, batch?.more ? 0 : EVERY_MS);
    };
    void turn();
  }

  stop() {
    this.#stopped = true;
    clearTimeout(this.#timer);
  }
}
