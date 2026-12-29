// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of question a peer can ask about the one object it proved a link to.

import { fromUtf8 } from '../../format/encoding/text.js';
import { DESCRIPTOR_PART_BYTES, MESSAGE } from '../wire/kinds.js';

const YES = Uint8Array.of(1);
const NO = Uint8Array.of(0);
const NOTHING = new Uint8Array(0);

const isAbout = (holding, key) => key === holding.root || key === holding.root + holding.meta;

async function sendDescriptor(channel, holding, key) {
  if (!isAbout(holding, key)) return channel.send(MESSAGE.DESC);
  const { bytes } = holding;
  for (let at = 0; at < bytes.length; at += DESCRIPTOR_PART_BYTES) {
    const part = bytes.subarray(at, at + DESCRIPTOR_PART_BYTES);
    const frame = new Uint8Array(1 + part.length);
    frame[0] = at + part.length < bytes.length ? 1 : 0;
    frame.set(part, 1);
    await channel.send(MESSAGE.DESC, frame);
  }
}

function mapOf(holding, key) {
  if (!isAbout(holding, key)) return NOTHING;
  const bits = new Uint8Array((holding.count + 7) >> 3);
  for (let i = 0; i < holding.count; i++) if (holding.has(i)) bits[i >> 3] |= 1 << (i & 7);
  return bits;
}

const heldBlock = (holding, digest) => {
  const index = holding.indexOf(digest);
  return index !== undefined && holding.has(index) ? index : -1;
};

const ANSWERS = {
  [MESSAGE.DESC]: sendDescriptor,
  [MESSAGE.MAP]: (channel, holding, key) => channel.send(MESSAGE.MAP, mapOf(holding, key)),
  [MESSAGE.HAVE]: (channel, holding, digest) => channel.send(MESSAGE.HAVE, heldBlock(holding, digest) >= 0 ? YES : NO),
  [MESSAGE.GETB]: async (channel, holding, digest) => {
    const index = heldBlock(holding, digest);
    await channel.send(MESSAGE.BLOCK, index >= 0 ? await holding.read(index) : NOTHING);
  },
  /* Whoever comes through a relay has no address to list */
  [MESSAGE.REG]: (channel) => channel.send(MESSAGE.REG, YES),
  [MESSAGE.PEX]: (channel) => channel.send(MESSAGE.PEX)
};

/** Make the answer to one message, or null when the session should end. */
export function createAnswer({ kind, body }) {
  const answer = ANSWERS[kind];
  return answer ? (channel, holding) => answer(channel, holding, fromUtf8(body)) : null;
}
