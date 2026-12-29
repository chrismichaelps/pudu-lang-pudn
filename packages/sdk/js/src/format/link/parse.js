// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { LINK_PREFIX, OBJECT_ID_PREFIX } from '../limits.js';
import { must } from '../problem.js';
import { createField } from './fields.js';

function decodeOr(text, fallback) {
  try {
    return decodeURIComponent(text);
  } catch {
    return fallback;
  }
}

/** Parse a `pudn://v1/` link. Bad hints and unknown parameters are ignored. */
export function parseLink(uri) {
  must(typeof uri === 'string' && uri.startsWith(LINK_PREFIX), `a link begins with ${LINK_PREFIX}`);
  const cut = uri.indexOf('?');
  must(cut > LINK_PREFIX.length, 'the link has no parameters');
  const objectId = decodeOr(uri.slice(LINK_PREFIX.length, cut), '');
  const link = { objectId, merkleRoot: '', meta: null, name: null, peers: [], relays: [], sources: [] };
  for (const pair of uri.slice(cut + 1).split('&')) {
    const eq = pair.indexOf('=');
    createField(link, pair.slice(0, Math.max(0, eq)))?.(decodeOr(pair.slice(eq + 1), ''));
  }
  must(link.merkleRoot !== '', 'the link has no root');
  must(link.objectId === OBJECT_ID_PREFIX + link.merkleRoot, 'object ID and root disagree');
  return link;
}
