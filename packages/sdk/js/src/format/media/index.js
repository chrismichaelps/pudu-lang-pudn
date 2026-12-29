// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of media a file can be.

import { lastPart } from '../path.js';
import { MEDIA_RULES } from './rules.js';

export const MEDIA_KINDS = ['unknown', 'video', 'audio', 'image', 'document', 'subtitle', 'binary'];
export const PLAIN_TYPE = 'application/octet-stream';
export const PLAIN_CONTAINER = 'binary';

/** Make a media type; a kind this version does not know becomes `unknown`. */
export function createMedia(kind = 'binary', mimeType = PLAIN_TYPE, container = PLAIN_CONTAINER) {
  return { kind: MEDIA_KINDS.includes(kind) ? kind : 'unknown', mimeType, container };
}

/** Classify content from its first bytes and its file name. */
export function detectMedia(head, path) {
  const base = lastPart(path);
  const ext = base.includes('.') ? base.slice(base.lastIndexOf('.') + 1).toLowerCase() : '';
  const [kind, mimeType, container] = MEDIA_RULES.find(([, , , matches]) => matches(head, ext)) ?? [];
  return createMedia(kind, mimeType, container);
}
