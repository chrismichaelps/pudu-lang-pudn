// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { DIGEST } from '../encoding/digest.js';
import { LINK_PREFIX, OBJECT_ID_PREFIX } from '../limits.js';
import { must } from '../problem.js';

function escapeComponent(text) {
  return encodeURIComponent(text).replace(/[!'()*]/g, (c) => '%' + c.charCodeAt(0).toString(16).toUpperCase());
}

/** Write a share link; the exact inverse of parseLink. */
export function formatLink({ merkleRoot: root, meta, name, peers = [], relays = [], sources = [] }) {
  must(DIGEST.test(root), 'a link needs a 64-character root');
  const parts = [['root', root]];
  if (meta) parts.push(['meta', meta]);
  if (name) parts.push(['name', escapeComponent(name)]);
  for (const peer of peers) parts.push(['peer', peer]);
  for (const relay of relays) parts.push(['relay', relay]);
  for (const source of sources) parts.push(['web', escapeComponent(source)]);
  return `${LINK_PREFIX}${OBJECT_ID_PREFIX}${root}?${parts.map(([key, value]) => `${key}=${value}`).join('&')}`;
}
