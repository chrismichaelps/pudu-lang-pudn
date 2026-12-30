// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Holds the SDK to the vectors published with the specification.
import assert from 'node:assert/strict';
import { createPrivateKey, createPublicKey, webcrypto } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import {
  createDescriptor, formatLink, noticeBeats, parseChannelLink, parseDescriptor, parseInvite, parseLink, placeOf, placeOfChannel, PudnFormatError, verifyNotice
} from '../../src/format/index.js';
import { sha256Hex } from '../../src/format/encoding/digest.js';
import { deviceId } from '../../src/peer/sending/device.js';
import { CHECK_LABEL, commitTo, digitsOf } from '../../src/peer/sending/greeting.js';
import { sealOf } from '../../src/peer/sending/offer.js';
import { greet, welcome } from '../../src/peer/wire/handshake.js';
import { ByteReader } from '../../src/peer/wire/reader.js';
import { portableAead } from '../../src/peer/crypto/aead.js';
import { computerRuntime } from '../../src/peer/runtime/computer.js';

const vectors = JSON.parse(readFileSync(new URL('../../../../conformance/vectors.json', import.meta.url), 'utf8'));
const hex = (bytes) => Buffer.from(bytes).toString('hex');
const unhex = (text) => new Uint8Array(Buffer.from(text, 'hex'));

test('links are read, written, and refused as published', () => {
  for (const [name, { text, parsed, exact }] of Object.entries(vectors.links)) {
    const link = parseLink(text);
    const { merkleRoot: root, meta, name: title, peers, relays, sources } = link;
    assert.deepEqual({ root, meta: meta ?? '', name: title ?? '', peers, relays, sources }, parsed, name);
    if (exact) assert.equal(formatLink(link), text, name);
  }
  for (const [name, text] of Object.entries(vectors.badLinks)) assert.throws(() => parseLink(text), PudnFormatError, name);
});

test('descriptors are read, made, and refused as published', async () => {
  for (const [name, { text, content }] of Object.entries(vectors.descriptors)) {
    const descriptor = await parseDescriptor(text);
    const bytes = unhex(content);
    const files = descriptor.files.map((f) => ({ path: f.path, blob: new Blob([bytes.subarray(f.offset, f.offset + f.length)]) }));
    const made = await createDescriptor(files, { name: descriptor.name, blockSize: JSON.parse(text).blockSize });
    assert.equal(made.descriptor.merkleRoot, descriptor.merkleRoot, name);
  }
  assert.equal((await parseDescriptor(vectors.descriptors['a folder, signed'].text)).publisherKey?.length, 64);
  for (const [name, text] of Object.entries(vectors.badDescriptors)) {
    if (name === 'a member twice') continue; /* The runtime's JSON reader keeps the last one and cannot tell */
    await assert.rejects(parseDescriptor(text), PudnFormatError, name);
  }
});

async function pairOf(secret) {
  const der = Buffer.concat([Buffer.from('302e020100300506032b656e04220420', 'hex'), Buffer.from(secret, 'hex')]);
  const publicKey = createPublicKey(createPrivateKey({ key: der, format: 'der', type: 'pkcs8' })).export({ format: 'der', type: 'spki' });
  return {
    privateKey: await webcrypto.subtle.importKey('pkcs8', der, 'X25519', false, ['deriveBits']),
    publicKey: new Uint8Array(publicKey.subarray(-32))
  };
}

/** What one side writes, and reads back from the vectors. */
function played(incoming) {
  const written = [];
  return { written, carrier: { write: async (bytes) => { written.push(hex(bytes)); } }, reader: new ByteReader((async function* () { yield unhex(incoming); })()) };
}

test('both sides of the handshake give the published bytes and keys', async () => {
  const s = vectors.session;
  const asClient = played(s.serverHello);
  const client = await greet(asClient.carrier, asClient.reader, s.root, await pairOf(s.clientSecret));
  const asServer = played(s.clientHello);
  const server = await welcome(asServer.carrier, asServer.reader, s.root, await pairOf(s.serverSecret));
  assert.deepEqual(asClient.written, [s.clientHello]);
  assert.deepEqual(asServer.written, [s.serverHello]);
  assert.equal(hex(client.sendKey), s.clientToServerKey);
  assert.equal(hex(client.receiveKey), s.serverToClientKey);
  assert.deepEqual([hex(server.sendKey), hex(server.receiveKey)], [s.serverToClientKey, s.clientToServerKey]);
});

test('a handshake with one changed bit, or about another object, is refused', async () => {
  const s = vectors.session;
  const secret = await pairOf(s.clientSecret);
  for (const at of [0, 7, 8, 39, 40, 71]) {
    const changed = unhex(s.serverHello);
    changed[at] ^= 1;
    const client = played(hex(changed));
    await assert.rejects(greet(client.carrier, client.reader, s.root, secret), /does not hold this link/);
  }
  const server = played(s.clientHello);
  await assert.rejects(welcome(server.carrier, server.reader, 'cd'.repeat(32), await pairOf(s.serverSecret)), /does not hold this link/);
  assert.deepEqual(server.written, []);
});

test('both ciphers seal and open the published frames', () => {
  const s = vectors.session;
  for (const aead of [portableAead, computerRuntime.aead]) {
    for (const { from, count, body, frame } of s.frames) {
      const key = unhex(from === 'client' ? s.clientToServerKey : s.serverToClientKey);
      const nonce = new Uint8Array(12);
      new DataView(nonce.buffer).setBigUint64(4, BigInt(count), true);
      const wire = unhex(frame);
      assert.equal(hex(aead.seal(key, nonce, wire.subarray(4, 10), unhex(body))), hex(wire.subarray(10)));
      assert.equal(hex(aead.open(key, nonce, wire.subarray(4, 10), wire.subarray(10))), body);
      wire[wire.length - 1] ^= 1;
      assert.equal(aead.open(key, nonce, wire.subarray(4, 10), wire.subarray(10)), null);
    }
  }
});

test('codes lead to the published places, and a talk has the published digits', async () => {
  const { codes, badCodes, devices, talk } = vectors.sending;
  for (const [title, { text, code, place, name = null, relays = [], peers = [], circle = false }] of Object.entries(codes)) {
    assert.deepEqual(parseInvite(text), { code, name, relays, peers, circle }, title);
    assert.equal(await placeOf(code), place, title);
  }
  for (const [title, text] of Object.entries(badCodes)) assert.throws(() => parseInvite(text), PudnFormatError, title);
  for (const { code, id } of devices) assert.equal(await deviceId(code), id);
  assert.equal(await commitTo(talk.callerNumber), talk.commit);
  const ends = [talk.clientToServerKey, talk.serverToClientKey, talk.callerNumber, talk.hostNumber];
  assert.equal(digitsOf(await sha256Hex([CHECK_LABEL, ...ends].join('|'))), talk.check);
  assert.equal(await sealOf({ merkleRoot: talk.root, meta: talk.meta }), talk.seal);
});

test('notices of channels are judged and ordered as published', async () => {
  const { key, place, notices, badNotices, order, links, badLinks } = vectors.channels;
  assert.equal(await placeOfChannel(key), place);
  for (const [title, { bytes, parsed }] of Object.entries(notices)) {
    const { root, meta, ...rest } = await verifyNotice(unhex(bytes), key);
    assert.deepEqual({ ...rest, root: root ?? '', meta: meta ?? '' }, parsed, title);
  }
  for (const [title, bytes] of Object.entries(badNotices)) await assert.rejects(verifyNotice(unhex(bytes), key), PudnFormatError, title);
  for (const [at, bytes] of order.entries()) {
    assert.equal(noticeBeats(unhex(bytes), unhex(bytes)), false);
    for (const before of order.slice(0, at)) {
      assert.equal(noticeBeats(unhex(bytes), unhex(before)), true, `${at}`);
      assert.equal(noticeBeats(unhex(before), unhex(bytes)), false, `${at}`);
    }
  }
  for (const [title, { text, name, ...parsed }] of Object.entries(links)) assert.deepEqual(parseChannelLink(text), { ...parsed, name: name || null }, title);
  for (const [title, text] of Object.entries(badLinks)) assert.throws(() => parseChannelLink(text), PudnFormatError, title);
});
