// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of value a link can carry.

import { DIGEST } from '../encoding/digest.js';
import { MAX_LINK_PEERS, MAX_LINK_RELAYS, MAX_LINK_SOURCES } from '../limits.js';
import { isPortableName } from '../path.js';
import { must } from '../problem.js';
import { endpoint } from './endpoint.js';
import { webAddress } from './web.js';

const digest = (link, key) => (value) => {
  must(!link[key] && DIGEST.test(value), 'a link digest is malformed or repeated');
  link[key] = value;
};

const name = (link, key) => (value) => {
  if (isPortableName(value)) link[key] = value;
};

const hints = (read, max) => (link, key) => (value) => {
  const address = read(value);
  if (address && link[key].length < max) link[key].push(address);
};

/** Parameter in the link, property it fills, and the reader for its kind. */
const FIELDS = {
  root: ['merkleRoot', digest],
  meta: ['meta', digest],
  name: ['name', name],
  peer: ['peers', hints(endpoint, MAX_LINK_PEERS)],
  relay: ['relays', hints(endpoint, MAX_LINK_RELAYS)],
  web: ['sources', hints(webAddress, MAX_LINK_SOURCES)]
};

/** Make the reader for one parameter, or null when this version does not know it. */
export function createField(link, parameter) {
  if (!Object.hasOwn(FIELDS, parameter)) return null;
  const [key, read] = FIELDS[parameter];
  return read(link, key);
}
