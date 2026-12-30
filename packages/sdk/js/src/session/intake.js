// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of thing a session can take in.

import { LINK_PREFIX } from '../format/limits.js';

const LINK_SCHEME = LINK_PREFIX.slice(0, LINK_PREFIX.indexOf('/'));

const INTAKES = {
  path: (path) => ({ path }),
  link: (link) => ({ link }),
  descriptor: (descriptor) => ({ descriptor })
};

/** What a session calls each choice of whether photos and films keep the place they were taken at. */
const LOCATIONS = new Map([[undefined, 'keep'], ['keep', 'keep'], ['leave-out', 'remove'], ['leave-out-if-known', 'try']]);

export function locationOf(choice) {
  const name = LOCATIONS.get(choice);
  if (!name) throw new TypeError(`location cannot be ${choice}`);
  return name;
}

/** Make the request body that hands one source of this kind to a session. */
export function createIntake(kind, source, { to, location, ...options } = {}) {
  return { ...INTAKES[kind](source), ...options, location: locationOf(location), downloadDir: to };
}

/** What a piece of text is: a share link, or the text of a descriptor. */
export const kindOfText = (text) => (text.startsWith(LINK_SCHEME) ? 'link' : 'descriptor');
