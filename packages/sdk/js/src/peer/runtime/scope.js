// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// How far an address reaches, so that strangers cannot send this program to private places.

import { BlockList, isIP } from 'node:net';
import { networkInterfaces } from 'node:os';

/** From the widest to the narrowest. */
export const SCOPE = Object.freeze({ NONE: 0, PUBLIC: 1, PRIVATE: 2, MACHINE: 3 });

const MAPPED = /^::ffff:(\d+\.\d+\.\d+\.\d+)$/i;
const FAMILY = { 4: 'ipv4', 6: 'ipv6' };

function listOf(...subnets) {
  const list = new BlockList();
  for (const [address, prefix] of subnets) list.addSubnet(address, prefix, FAMILY[isIP(address)]);
  return list;
}

/* The first list that holds an address decides */
const RANGES = [
  [SCOPE.MACHINE, listOf(['127.0.0.0', 8], ['::1', 128])],
  [SCOPE.NONE, listOf(['0.0.0.0', 8], ['224.0.0.0', 3], ['::', 96], ['ff00::', 8])],
  [SCOPE.PRIVATE, listOf(['10.0.0.0', 8], ['100.64.0.0', 10], ['169.254.0.0', 16], ['172.16.0.0', 12], ['192.168.0.0', 16],
    ['fc00::', 7], ['fe80::', 10])]
];

/** An IPv4 address carried in an IPv6 one counts as itself. */
function plain(ip) {
  if (isIP(ip) !== 6) return ip;
  const { hostname } = new URL(`http://[${ip.split('%')[0]}]/`);
  const [, high, low] = /^\[::ffff:([0-9a-f]+):([0-9a-f]+)\]$/.exec(hostname) ?? [];
  if (high === undefined) return MAPPED.exec(ip)?.[1] ?? hostname.slice(1, -1);
  return [high, low].map((part) => parseInt(part, 16)).flatMap((n) => [n >> 8, n & 255]).join('.');
}

/** Scope of a numeric address; a name has none. */
export function scopeOf(host) {
  if (!isIP(host)) return SCOPE.NONE;
  const ip = plain(host);
  return RANGES.find(([, list]) => list.check(ip, FAMILY[isIP(ip)]))?.[0] ?? SCOPE.PUBLIC;
}

const isOwn = (ip) => scopeOf(ip) === SCOPE.MACHINE ||
  Object.values(networkInterfaces()).flat().some(({ address }) => plain(address) === plain(ip));

/**
 * Whether to connect where a peer sends us: never to a narrower place than the peer itself is in,
 * and to this computer only when the peer is on it.
 */
export function mayDial(toldBy, host) {
  const scope = scopeOf(host);
  return scope !== SCOPE.NONE && scope <= scopeOf(toldBy) && (isOwn(toldBy) || !isOwn(host));
}

/** Whether a stranger's link may make this program ask a server at this address. */
export const isPublic = (ip) => scopeOf(ip) === SCOPE.PUBLIC && !isOwn(ip);
