// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Web requests a program makes on behalf of a link, which may come from a stranger.

import { lookup } from 'node:dns/promises';
import { BlockList, isIP } from 'node:net';
import { PudnError } from '../../content/problem.js';

const MAX_HOPS = 5;
const NEARBY = new BlockList();
for (const [address, prefix] of [
  ['0.0.0.0', 8], ['10.0.0.0', 8], ['100.64.0.0', 10], ['127.0.0.0', 8], ['169.254.0.0', 16],
  ['172.16.0.0', 12], ['192.168.0.0', 16], ['224.0.0.0', 3]
]) NEARBY.addSubnet(address, prefix, 'ipv4');
for (const [address, prefix] of [['::', 96], ['fc00::', 7], ['fe80::', 10], ['ff00::', 8]]) NEARBY.addSubnet(address, prefix, 'ipv6');

async function mustBePublic({ hostname }) {
  const name = hostname.replace(/^\[|\]$/g, '');
  const found = isIP(name) ? [{ address: name, family: isIP(name) }] : await lookup(name, { all: true });
  if (found.some(({ address, family }) => NEARBY.check(address, family === 6 ? 'ipv6' : 'ipv4'))) {
    throw new PudnError('the link names a web server on a private network');
  }
}

/** Fetch without letting a link reach servers only this computer can. `nearby` lifts that. */
export async function fetchPublic(address, { nearby = false, ...options } = {}) {
  if (nearby) return fetch(address, options);
  let url = new URL(address);
  for (let hop = 0; hop < MAX_HOPS; hop++) {
    await mustBePublic(url);
    const reply = await fetch(url, { ...options, redirect: 'manual' });
    const next = reply.status >= 300 && reply.status < 400 && reply.headers.get('location');
    if (!next) return reply;
    await reply.body?.cancel();
    const target = new URL(next, url);
    if (url.protocol === 'https:' && target.protocol !== 'https:') break;
    url = target;
  }
  throw new PudnError('the web server sends requests elsewhere');
}
