// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Both ends show a number only after the caller is bound to its own, so nobody in between can choose digits that match.

import { cleanText } from '../../format/encoding/clean.js';
import { DIGEST, sha256Hex } from '../../format/encoding/digest.js';
import { toHex } from '../../format/encoding/hex.js';
import { TalkEnd } from './line.js';

const NAME_BYTES = 63;
export const CHECK_LABEL = 'PUDN-DROP-CHECK-V1';

const createNumber = () => toHex(crypto.getRandomValues(new Uint8Array(32)));
export const commitTo = (number) => sha256Hex(`PUDN-DROP-COMMIT-V1|${number}`);
/** Six digits out of a digest, for people to compare. */
export const digitsOf = (digest) => String(parseInt(digest.slice(0, 8), 16) % 1000000).padStart(6, '0');
const facts = ({ name, relays }) => ({ name, relays });
const broken = () => new TalkEnd('broken', 'The line broke.');

async function meeting(line, isCaller, ofCaller, ofHost, them) {
  const digest = await line.fingerprint(CHECK_LABEL, isCaller, ofCaller, ofHost);
  return { check: digitsOf(digest), name: cleanText(them.name, NAME_BYTES) };
}

/** Greet the host of a place, and say whether something is brought or wanted. */
export async function greetHost(line, way, self) {
  const mine = createNumber();
  await line.say('hello', { way, commit: await commitTo(mine), ...facts(self) });
  const them = await line.expect('welcome');
  if (!DIGEST.test(them.number)) throw broken();
  await line.say('number', { number: mine });
  return meeting(line, true, mine, them.number, them);
}

/** Answer somebody who came, after their hello was heard. */
export async function greetCaller(line, hello, self) {
  if (!DIGEST.test(hello.commit)) throw broken();
  const mine = createNumber();
  await line.say('welcome', { number: mine, ...facts(self) });
  const { number } = await line.expect('number');
  if (!DIGEST.test(number) || await commitTo(number) !== hello.commit) throw broken();
  return meeting(line, false, number, mine, hello);
}
