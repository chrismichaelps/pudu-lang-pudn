// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Sending between programs, pages and sessions, which all speak the same way.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { cleanText, createCode, createDescriptor, formatInvite, parseInvite, placeOf, readCode, showCode } from '../../src/format/index.js';
import { connect } from '../../src/node.js';
import * as computer from '../../src/peer/computer.js';
import { Line } from '../../src/peer/sending/line.js';
import * as page from '../../src/peer/index.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-sending-'));
const photo = randomBytes(900_000);
let relaying;
let relay;
let session;

const objectOf = (path, bytes) => createDescriptor([{ path, blob: new Blob([bytes]) }]);
const bytesOf = async (object) => Buffer.from(await object.files[0].arrayBuffer());
const next = (emitter, event) => new Promise((resolve) => emitter.once(event, resolve));

async function until(guest, ...states) {
  while (states.length > 0 && !states.includes(guest.state)) await next(guest, 'change');
  return guest;
}

async function guestOf(meeting, ...states) {
  return until(meeting.guests[0]?.check ? meeting.guests[0] : await next(meeting, 'guest'), ...states);
}

/** The first guest of the session in this state. */
async function seen(state, drop) {
  for (let tries = 0; tries < 400; tries++) {
    const { drops } = await session.request('GET', '/drops');
    const guest = drops.filter(({ id }) => !drop || id === drop).flatMap(({ guests }) => guests).find((one) => one.state === state);
    if (guest) return guest;
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  throw new Error(`nobody is ${state}`);
}

before(async () => {
  const probe = createServer();
  const port = await new Promise((resolve) => probe.listen(0, '127.0.0.1', () => resolve(probe.address().port)));
  await new Promise((resolve) => probe.close(resolve));
  relay = `127.0.0.1:${port}`;
  Object.assign(process.env, { PUDN_LOCAL_ONLY: '1', PUDN_NO_DISCOVERY: '1', PUDN_DOWNLOADS: join(work, 'downloads') });
  relaying = spawn(command, ['relay', '--port', String(port), '--no-discovery']);
  await new Promise((resolve) => relaying.stdout.once('data', resolve));
  process.env.PUDN_RELAY = relay;
  writeFileSync(join(work, 'photo.raw'), photo);
  session = await connect({ home: join(work, 'home'), command });
  await session.request('POST', '/drops/name', { name: 'Desk' });
});

after(async () => {
  session?.close();
  await session?.shutdown().catch(() => {});
  relaying?.kill();
  rmSync(work, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
});

test('codes and invitations', async () => {
  for (const staysOpen of [false, true]) {
    const code = createCode({ staysOpen });
    assert.equal(code.length, staysOpen ? 26 : 12);
    assert.equal(readCode(` ${showCode(code).toLowerCase()} `), code);
    for (let i = 0; i < code.length; i++) assert.throws(() => readCode(code.slice(0, i) + (code[i] === '7' ? '8' : '7') + code.slice(i + 1)));
  }
  assert.equal(readCode('oloo-oooo-ooo3'), '010000000003');
  const invite = { code: '010000000003', name: 'A b', relays: ['10.0.0.1:5'], peers: [], circle: false };
  assert.deepEqual(parseInvite(formatInvite(invite)), invite);
  assert.deepEqual(parseInvite(formatInvite(invite, { page: 'https://example.org/get#old' })), invite);
  assert.equal(parseInvite(formatInvite({ ...invite, circle: true })).circle, true);
  assert.match(formatInvite(invite, { page: 'https://example.org/get' }), /^https:\/\/example\.org\/get#drop\/v1\//);
  assert.match(await placeOf('010000000003'), /^[0-9a-f]{64}$/);
  assert.equal(cleanText('a\u001b[2Jb\u202ec\nd', 15), 'a[2Jbcd');
  assert.equal(cleanText('abé', 3), 'ab');
});

test('a page gives to a page', async (t) => {
  const place = await page.openPlace({ give: [await objectOf('photo.raw', photo)], note: 'From the beach', name: 'Ana', relays: [relay] });
  t.after(() => place.close());
  const visit = await page.visitPlace(place.link, { name: 'Ben' });
  t.after(() => visit.close());
  const guest = await guestOf(visit, 'asking');
  assert.deepEqual([guest.name, guest.note, guest.totalBytes, guest.items[0].name], ['Ana', 'From the beach', photo.length, 'photo.raw']);
  assert.equal(guest.check, place.guests[0].check);
  assert.equal(place.guests[0].name, 'Ben');
  guest.accept();
  await until(guest, 'delivered');
  await until(place.guests[0], 'delivered');
  assert.deepEqual(await bytesOf(guest.objects[0]), photo);
  assert.deepEqual([place.state, visit.state], ['done', 'done']);
});

test('a no is told, and does not use the place up', async (t) => {
  const place = await computer.openPlace({ relays: [relay] });
  t.after(() => place.close());
  const first = await computer.visitPlace(place.link, { note: 'Buy this' });
  t.after(() => first.close());
  (await guestOf(place, 'asking')).decline();
  await until(await guestOf(first), 'declined');
  assert.equal(place.state, 'waiting');
  const second = await computer.visitPlace(place.link, { note: 'Hello' });
  t.after(() => second.close());
  const guest = await until(await next(place, 'guest'), 'asking');
  assert.equal(guest.note, 'Hello');
  guest.accept();
  await until(guest, 'delivered');
  assert.equal(place.state, 'done');
});

test('a page gives to a session, by the code alone', async (t) => {
  const place = await page.openPlace({ give: [await objectOf('from a page.raw', photo)], name: 'Phone', relays: [relay] });
  t.after(() => place.close());
  const drop = await session.request('POST', '/drops/call', { to: place.code });
  const guest = await seen('asking', drop.id);
  assert.deepEqual([guest.name, guest.check], ['Phone', place.guests[0].check]);
  await session.request('POST', '/drops/answer', { guest: guest.id, accept: true });
  await until(place.guests[0], 'delivered');
  assert.deepEqual(readFileSync(join(work, 'downloads', 'from a page.raw')), photo);
});

test('a session gives to a page', async (t) => {
  const drop = await session.request('POST', '/drops/open', { paths: [join(work, 'photo.raw')], confirm: true });
  const visit = await page.visitPlace(drop.link, { name: 'Phone' });
  t.after(() => visit.close());
  const asked = await seen('asking', drop.id);
  assert.equal(asked.name, 'Phone');
  await session.request('POST', '/drops/answer', { guest: asked.id, accept: true });
  const guest = await guestOf(visit, 'asking');
  assert.deepEqual([guest.name, guest.check], ['Desk', asked.check]);
  guest.accept();
  await until(guest, 'delivered');
  assert.deepEqual(await bytesOf(guest.objects[0]), photo);
  assert.equal((await seen('delivered', drop.id)).movedBytes, photo.length);
});

test('pages bring things to a session that takes them unasked', async (t) => {
  const drop = await session.request('POST', '/drops/open', { way: 'take', uses: 0, lifetime: 0, takeAll: true, mostBytes: 1000 });
  for (const name of ['one', 'two', 'three']) {
    const visit = await page.visitPlace(drop.link, { give: [await objectOf(`${name}.txt`, name)] });
    t.after(() => visit.close());
    await until(await guestOf(visit), 'delivered');
    assert.equal(readFileSync(join(work, 'downloads', `${name}.txt`), 'utf8'), name);
  }
  await session.request('POST', '/drops/close', { drop: drop.id });
});

test('an end that promises one thing and sends another is refused', async (t) => {
  const honest = await objectOf('small.txt', 'small');
  const other = await objectOf('other.txt', 'other');
  const place = await computer.openPlace({ give: [{ ...honest, get link() { return other.link; } }], relays: [relay] });
  t.after(() => place.close());
  const visit = await computer.visitPlace(place.link);
  t.after(() => visit.close());
  const guest = await guestOf(visit, 'asking');
  guest.accept();
  await until(guest, 'failed');
  assert.equal(guest.objects.length, 0);
});

test('waiting ends in time, and closing frees the other end', async () => {
  const short = await page.openPlace({ relays: [relay], seconds: 1 });
  assert.equal(await next(short, 'end'), 'expired');
  const place = await page.openPlace({ note: 'x', relays: [relay] });
  const visit = await page.visitPlace(place.link);
  const guest = await guestOf(visit, 'asking');
  place.close();
  await until(guest, 'failed');
  visit.close();
  await assert.rejects(page.openPlace({ relays: [] }), /relay/);
  await assert.rejects(page.visitPlace('0000-0000-0001'), /code/);
});

test('a limit that makes no sense is refused, and none means asking', async (t) => {
  for (const takeUpTo of [-1, NaN, '1000', 1.5, {}]) {
    await assert.rejects(page.openPlace({ relays: [relay], takeUpTo }), /takeUpTo/);
    await assert.rejects(session.sending.open({ takeUpTo }), /takeUpTo/);
  }
  for (const takeUpTo of [null, undefined, 0]) {
    const drop = await session.sending.open({ takeUpTo });
    assert.equal(drop.takeAll, false);
    await session.sending.close(drop);
  }
  const place = await page.openPlace({ relays: [relay], takeUpTo: 10 });
  t.after(() => place.close());
  const visit = await page.visitPlace(place.link, { give: [await objectOf('eleven.txt', 'eleven char')] });
  t.after(() => visit.close());
  await guestOf(place, 'asking');
});

test('whoever talks without end is cut off', async () => {
  let sent = 0;
  let closed = false;
  const line = new Line({
    receive: async () => { sent += 1; await null; return { kind: 9, body: new TextEncoder().encode('\0{"say":"wait"}') }; },
    close: () => { closed = true; }
  });
  await new Promise((resolve) => line.ended.addEventListener('abort', resolve, { once: true }));
  assert.ok(closed && sent < 40);
});
