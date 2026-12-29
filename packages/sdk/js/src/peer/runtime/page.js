// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';
import { dialWebSocket } from '../carrier/websocket.js';
import { portableAead } from '../crypto/aead.js';

const LOOPBACK = /^(127\.|localhost:|\[::1\])/;

/** A secure page may only open secure connections, and port 443 always speaks TLS. */
function relayUrl(address) {
  if (/^wss?:\/\//.test(address)) return address;
  const secure = address.endsWith(':443') || (globalThis.location?.protocol === 'https:' && !LOOPBACK.test(address));
  return `${secure ? 'wss' : 'ws'}://${address}/`;
}

/** What a browser page has to build connections with. */
export const pageRuntime = Object.freeze({
  aead: portableAead,
  canDial: false,
  mayDial: () => false,
  dialPeer() { throw new PudnError('a page cannot open a direct connection'); },
  dialRelay: (address, signal) => dialWebSocket(relayUrl(address), signal),
  /* The browser itself keeps pages away from private networks */
  fetch: (url, { nearby, ...options }) => fetch(url, { ...options, credentials: 'omit', referrerPolicy: 'no-referrer' })
});
