// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Work } from './work.js';

/** An object of an engine that reports every block, and also what it is busy with. */
export class EngineWork extends Work {
  /* The state is told last, whether or not the blocks are known */
  recallsAt(event) { return event === 'state'; }

  get asks() { return Boolean(this.info?.downloaded); }

  update(info) { this.info = info; }
}
