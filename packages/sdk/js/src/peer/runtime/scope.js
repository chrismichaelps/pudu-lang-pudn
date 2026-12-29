// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// How far an address reaches, so that strangers cannot send this program to private places.

import { BlockList, isIP } from 'node:net';
import { networkInterfaces } from 'node:os';

/** From the widest to the narrowest. */
export const SCOPE = Object.freeze({ NONE: 0, PUBLIC: 1, PRIVATE: 2, MACHINE: 3 });

const FAMILY = { 4: 'ipv4', 6: 'ipv6' };

function listOf(...subnets) {
  const list = new BlockList();
  for (const [address, prefix] of subnets) list.addSubnet(address, prefix, FAMILY[isIP(address)]);
  return list;
}

/* The first list that holds an address decides */
const RANGES = [
  [SCOPE.MACHINE, listOf(['127.0.0.0', 8], ['::1', 128])],
  [SCOPE.NONE, listOf(['0.0.0.0', 8], ['224.0.0.0', 3], ['2001::', 32])],
  [SCOPE.PRIVATE, listOf(['10.0.0.0', 8], ['100.64.0.0', 10], ['169.254.0.0', 16], ['172.16.0.0', 12], ['192.168.0.0', 16],
    ['fc00::', 7], ['fe80::', 10])],
  [SCOPE.PUBLIC, listOf(['0.0.0.0', 0], ['2000::', 3])]
];

/* Where the forms that carry an IPv4 address keep it: mapped, NAT64 and 6to4 */
const CARRIERS = [
  { at: 6 }, { list: listOf(['64:ff9b::', 96]), at: 6 }, { list: listOf(['2002::', 16]), at: 1 }
];

/** The eight numbers of an IPv6 address. */
function numbersOf(ip) {
  const [head, tail] = new URL(`http://[${ip}]/`).hostname.slice(1, -1).split('::').map((side) => side.split(':').filter(Boolean));
  const middle = tail ? Array(8 - head.length - tail.length).fill('0') : [];
  return [...head, ...middle, ...(tail ?? [])].map((part) => parseInt(part, 16));
}

/** An IPv4 address carried in an IPv6 one counts as itself. */
function plain(address) {
  const [ip] = address.split('%');
  if (isIP(ip) !== 6) return ip;
  const numbers = numbersOf(ip);
  const carrier = numbers.slice(0, 5).every((n) => n === 0) && numbers[5] === 0xffff ? CARRIERS[0]
    : CARRIERS.slice(1).find(({ list }) => list.check(ip, 'ipv6'));
  return carrier ? numbers.slice(carrier.at, carrier.at + 2).flatMap((n) => [n >> 8, n & 255]).join('.') : ip;
}

/** Scope of a numeric address; a name has none. */
export function scopeOf(host) {
  if (!isIP(host)) return SCOPE.NONE;
  const ip = plain(host);
  return RANGES.find(([, list]) => list.check(ip, FAMILY[isIP(ip)]))?.[0] ?? SCOPE.NONE;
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
