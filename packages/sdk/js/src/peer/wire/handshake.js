// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The link-bound handshake: both ends prove they hold the link before anything else is said.

import { PudnError } from '../../content/problem.js';
import { utf8 } from '../../format/encoding/text.js';
import { concat, sameBytes } from '../crypto/bytes.js';
import { agree, createKeyPair, deriveKey, hmac, sha256 } from '../crypto/keys.js';
import { CAPABILITY, HELLO_BYTES, OPEN_BYTES } from './kinds.js';

const MAGIC = utf8('PSW2');
const OFFERED = CAPABILITY.AEAD | CAPABILITY.PEX | CAPABILITY.MAP;

const linkKey = (root) => sha256(utf8(`PUDN-LINK-V1|${root}`));
const prove = (key, role, ...seen) => hmac(key, concat(utf8(role), ...seen));

function opening(publicKey) {
  const caps = new Uint8Array(4);
  new DataView(caps.buffer).setUint32(0, OFFERED);
  return concat(MAGIC, caps, publicKey);
}

async function finish({ key, client, server, pair, isClient }) {
  const theirs = isClient ? server : client;
  const secret = await agree(pair.privateKey, theirs.slice(8, OPEN_BYTES));
  const salt = await prove(key, 'session.', client, server);
  const up = await deriveKey(salt, secret, 'pudn-c2s-key');
  const down = await deriveKey(salt, secret, 'pudn-s2c-key');
  const caps = OFFERED & new DataView(theirs.buffer, theirs.byteOffset).getUint32(4);
  return { caps, sendKey: isClient ? up : down, receiveKey: isClient ? down : up };
}

/** Open a session about the object with this root. */
export async function greet(carrier, reader, root, pair) {
  pair ??= await createKeyPair();
  const key = await linkKey(root);
  const mine = opening(pair.publicKey);
  const client = concat(mine, await prove(key, 'client..', mine));
  await carrier.write(client);
  const server = await reader.take(HELLO_BYTES);
  const proof = await prove(key, 'server..', client, server.subarray(0, OPEN_BYTES));
  if (!sameBytes(server.subarray(0, 4), MAGIC) || !sameBytes(proof, server.subarray(OPEN_BYTES))) {
    throw new PudnError('the other side does not hold this link');
  }
  return finish({ key, client, server, pair, isClient: true });
}

/** Accept a session about the object with this root; a caller without its link gets no answer. */
export async function welcome(carrier, reader, root, pair) {
  const client = await reader.take(HELLO_BYTES);
  const key = await linkKey(root);
  const proof = await prove(key, 'client..', client.subarray(0, OPEN_BYTES));
  if (!sameBytes(client.subarray(0, 4), MAGIC) || !sameBytes(proof, client.subarray(OPEN_BYTES))) {
    throw new PudnError('the caller does not hold this link');
  }
  pair ??= await createKeyPair();
  const mine = opening(pair.publicKey);
  const server = concat(mine, await prove(key, 'server..', client, mine));
  await carrier.write(server);
  return finish({ key, client, server, pair, isClient: false });
}
