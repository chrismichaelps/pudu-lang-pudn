// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Work } from './work.js';

/** An object of a session on the computer, which reports totals and not single blocks. */
export class SessionWork extends Work {
  update(info, at) {
    const before = this.info;
    this.info = info;
    this.isReady = Number(info.blockCount) > 0;
    this.name = String(info.name || this.name);
    this.link = String(info.link || this.link);
    this.root ||= String(info.objectId ?? '').replace(/^.*:/, '');
    this.size = Number(info.totalBytes) || 0;
    this.signed = info.signed ? String(info.publisherKey) : null;
    this.here = Number(info.doneBlocks) || 0;
    this.hereBytes = Number(info.doneBytes) || 0;
    if (!before) return;
    this.down.add(at, Math.max(0, this.hereBytes - Number(before.doneBytes)));
    this.up.add(at, Math.max(0, Number(info.uploadedBytes) - Number(before.uploadedBytes)));
  }

  recallsAt() { return true; }
  get connected() { return Number(this.info?.peersActive) || 0; }
  get isWhole() { return this.isReady && this.here === Number(this.info.blockCount); }
}
