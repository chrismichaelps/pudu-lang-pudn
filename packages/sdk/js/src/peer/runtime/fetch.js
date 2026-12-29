// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Web requests a program makes on behalf of a link, which may come from a stranger.

import { lookup } from 'node:dns';
import { once } from 'node:events';
import http from 'node:http';
import https from 'node:https';
import { isIP } from 'node:net';
import { Readable } from 'node:stream';
import { PudnError } from '../../content/problem.js';
import { isPublic } from './scope.js';

const MAX_HOPS = 5;

const refusal = () => new PudnError('the link names a web server on a private network');

/** Looks a name up for the connection itself, so what was checked is what is connected to. */
function lookupPublic(name, options, done) {
  lookup(name, { ...options, all: true }, (error, found) => {
    if (error) return done(error);
    if (found.length === 0 || !found.every(({ address }) => isPublic(address))) return done(refusal());
    return options.all ? done(null, found) : done(null, found[0].address, found[0].family);
  });
}

const CLIENTS = {
  'http:': { client: http, agent: new http.Agent({ keepAlive: true, lookup: lookupPublic }) },
  'https:': { client: https, agent: new https.Agent({ keepAlive: true, lookup: lookupPublic }) }
};

async function ask(url, { headers, signal }) {
  const name = url.hostname.replace(/^\[|\]$/g, '');
  const { client, agent } = CLIENTS[url.protocol] ?? {};
  if (!client) throw new PudnError('the web server sends requests elsewhere');
  if (isIP(name) && !isPublic(name)) throw refusal();
  const request = client.get(url, { agent, headers: { 'Accept-Encoding': 'identity', ...headers }, signal });
  let reply = null;
  request.on('error', (error) => reply?.destroy(error)); /* One may come long after the answer began */
  [reply] = await once(request, 'response');
  reply.on('error', () => {}); /* Whoever reads the body hears of it there */
  return reply;
}

/** Fetch without letting a link reach servers only this computer can. `nearby` lifts that. */
export async function fetchPublic(address, { nearby = false, ...options } = {}) {
  if (nearby) return fetch(address, options);
  let url = new URL(address);
  for (let hop = 0; hop < MAX_HOPS; hop++) {
    const reply = await ask(url, options);
    const { statusCode: status, headers } = reply;
    if (status < 300 || status >= 400) {
      const empty = status === 204;
      if (empty) reply.resume();
      return new Response(empty ? null : Readable.toWeb(reply), { status });
    }
    reply.destroy();
    if (!headers.location) break;
    const target = new URL(headers.location, url);
    if (url.protocol === 'https:' && target.protocol !== 'https:') break;
    url = target;
  }
  throw new PudnError('the web server sends requests elsewhere');
}
