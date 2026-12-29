// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { ContentFile } from '../content/file.js';
import { PudnError } from '../content/problem.js';

/** One file inside an object, read through the session's local address. */
export class PudnFile extends ContentFile {
  async open(start, end, signal) {
    const reply = await fetch(this.streamUrl, { headers: { Range: `bytes=${start}-${end}` }, signal });
    if (!reply.ok) throw new PudnError(`could not read ${this.path}`, { status: reply.status });
    return reply;
  }
}
