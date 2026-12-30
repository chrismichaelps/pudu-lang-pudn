// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of place an object's blocks can come from.

import { meet } from '../relay.js';
import { PeerSource } from './peer.js';
import { WebSource } from './web.js';

const SOURCES = {
  peer: async ({ address, link, runtime, signal }) => {
    const carrier = await runtime.dialPeer(address, signal);
    return PeerSource.open(carrier, link, runtime.aead, (host) => runtime.mayDial(carrier.remoteHost, host));
  },
  relay: async ({ address, link, runtime, signal, mirror }) =>
    PeerSource.open(await meet((s) => runtime.dialRelay(address, s), link.merkleRoot, signal), link, runtime.aead, null, mirror),
  web: async ({ address, runtime, nearby }) =>
    new WebSource(address, (url, options) => runtime.fetch(url, { ...options, nearby }))
};

/** Connect to one source. All kinds answer descriptor, map, others, block and close. */
export const createSource = (kind, options) => SOURCES[kind](options);

/** Everything a link names that this runtime can reach, as kind and address. */
export function sourcesOf(link, runtime) {
  return [
    ...(runtime.canDial ? link.peers.map((address) => ({ kind: 'peer', address })) : []),
    ...link.relays.map((address) => ({ kind: 'relay', address })),
    ...link.sources.map((address) => ({ kind: 'web', address }))
  ];
}
