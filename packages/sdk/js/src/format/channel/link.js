// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { cleanText } from '../encoding/clean.js';
import { DIGEST, sha256Hex } from '../encoding/digest.js';
import { MAX_LINK_PEERS, MAX_LINK_RELAYS } from '../limits.js';
import { endpoint } from '../link/endpoint.js';
import { must } from '../problem.js';

const MARK = 'channel/v1/';
const KEY_DIGITS = 64;
const NAME_BYTES = 64;

function keep(list, address, max) {
  if (address && list.length < max) list.push(address);
}

const READERS = {
  at: (link, value) => { link.at = /^\d{1,16}$/.test(value) && Number.isSafeInteger(Number(value)) ? Number(value) : 0; },
  name: (link, value) => { link.name = cleanText(value, NAME_BYTES) || null; },
  relay: (link, value) => keep(link.relays, endpoint(value), MAX_LINK_RELAYS),
  peer: (link, value) => keep(link.peers, endpoint(value), MAX_LINK_PEERS)
};

function decode(text) {
  try {
    return decodeURIComponent(text);
  } catch {
    return '';
  }
}

/** Read the link of a channel, also behind the # of a web address. `at` is how far the channel was when the link was made. */
export function parseChannelLink(text) {
  const at = typeof text === 'string' ? text.indexOf(MARK) : -1;
  const rest = at < 0 ? '' : text.slice(at + MARK.length).split(/[#\s]/, 1)[0];
  const key = rest.slice(0, KEY_DIGITS);
  must(DIGEST.test(key) && (rest.length === KEY_DIGITS || rest[KEY_DIGITS] === '?'), 'this is not the link of a channel');
  const link = { key, at: 0, name: null, relays: [], peers: [] };
  for (const pair of rest.slice(KEY_DIGITS + 1).split('&')) {
    const cut = pair.indexOf('=');
    const name = pair.slice(0, Math.max(0, cut));
    if (Object.hasOwn(READERS, name)) READERS[name](link, decode(pair.slice(cut + 1)));
  }
  return link;
}

/** Where those who know the key of a channel meet. */
export const placeOfChannel = (key) => sha256Hex(`PUDN-CHANNEL-V1|${key}`);
