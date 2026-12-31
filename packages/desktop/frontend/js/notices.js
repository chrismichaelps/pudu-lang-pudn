/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* What a person is told while they look elsewhere: a finished download, and how many are on their way. */

import { frame, notify } from './bridge.js';
import { say } from './pieces.js';
import { preferences } from './settings.js';

let badge = '';

export function finished(item) {
  if (document.hasFocus()) say(`“${item.name}” is here`);
  else if (preferences()?.notifyDone) notify(`done:${item.id}`, 'Download finished', item.name).catch(() => {});
}

export function count({ counts }) {
  const next = counts.downloading > 0 ? String(counts.downloading) : '';
  if (next === badge) return;
  badge = next;
  frame.setBadge?.(next)?.catch?.(() => {});
}
