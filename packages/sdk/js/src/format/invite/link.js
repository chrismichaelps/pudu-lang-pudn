// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { MAX_LINK_PEERS, MAX_LINK_RELAYS } from '../limits.js';
import { cleanText } from '../encoding/clean.js';
import { endpoint } from '../link/endpoint.js';
import { must } from '../problem.js';
import { readCode } from './code.js';

const MARK = 'drop/v1/';
const NAME_BYTES = 63;

const READERS = {
  name: (invite, value) => { invite.name = cleanText(value, NAME_BYTES) || null; },
  relay: (invite, value) => keep(invite.relays, endpoint(value), MAX_LINK_RELAYS),
  peer: (invite, value) => keep(invite.peers, endpoint(value), MAX_LINK_PEERS),
  circle: (invite, value) => { invite.circle = value === '1'; }
};

function keep(list, address, max) {
  if (address && list.length < max) list.push(address);
}

function decode(text) {
  try {
    return decodeURIComponent(text);
  } catch {
    return '';
  }
}

/** Read a code, or any link that holds one, also behind the # of a web address. */
export function parseInvite(text) {
  must(typeof text === 'string', 'an invitation is text');
  const at = text.indexOf(MARK);
  const rest = at < 0 ? text : text.slice(at + MARK.length).split(/[#\s]/, 1)[0];
  const [code, ...queries] = at < 0 ? [rest] : rest.split('?');
  const invite = { code: readCode(code), name: null, relays: [], peers: [], circle: false };
  for (const pair of queries.join('?').split('&')) {
    const cut = pair.indexOf('=');
    const key = pair.slice(0, Math.max(0, cut));
    if (Object.hasOwn(READERS, key)) READERS[key](invite, decode(pair.slice(cut + 1)));
  }
  return invite;
}

/** Write an invitation. `page` puts it behind the # of a web address, which the web server never sees. */
export function formatInvite({ code, name, relays = [], peers = [], circle = false }, { page } = {}) {
  const hints = [
    ...(name ? [`name=${encodeURIComponent(name)}`] : []),
    ...relays.map((relay) => `relay=${relay}`),
    ...peers.map((peer) => `peer=${peer}`),
    ...(circle ? ['circle=1'] : [])
  ];
  const body = `${MARK}${readCode(code)}${hints.length > 0 ? `?${hints.join('&')}` : ''}`;
  return page ? `${page.split('#', 1)[0]}#${body}` : `pudn://${body}`;
}
