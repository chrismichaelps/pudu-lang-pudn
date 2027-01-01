// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Pages, programs and sessions in one circle of devices.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { createCode, createDescriptor, formatInvite, parseInvite, placeOf } from '../../src/format/index.js';
import { connect } from '../../src/node.js';
import * as computer from '../../src/peer/computer.js';
import * as page from '../../src/peer/index.js';
import { computerRuntime } from '../../src/peer/runtime/computer.js';
import { greetHost } from '../../src/peer/sending/greeting.js';
import { Place } from '../../src/peer/sending/place.js';
import { ELSEWHERE, guessKind, markOf, readDevice } from '../../src/peer/sending/device.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-circle-'));
const photo = randomBytes(700_000);
let relaying;
let relay;
let session;

const objectOf = (path, bytes) => createDescriptor([{ path, blob: new Blob([bytes]) }]);
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/** Ask again and again until there is an answer. */
async function eventually(what, look) {
  for (let tries = 0; tries < 400; tries++) {
    const found = await look();
    if (found) return found;
    await pause(50);
  }
  throw new Error(`never happened: ${what}`);
}

const names = (circle) => circle.devices.map(({ name }) => name).sort().join(' ');
const sees = (circle, expected) => eventually(`${expected}, but ${names(circle)}`, () => names(circle) === expected);
const deviceOf = (circle, name) => circle.devices.find((device) => device.name === name);
const ofSession = async (id) => (await session.request('GET', '/drops')).drops.find((drop) => drop.id === id);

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
  await session.sending.introduce('Desk', { device: 'laptop' });
});

after(async () => {
  session?.close();
  await session?.shutdown().catch(() => {});
  relaying?.kill();
  rmSync(work, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
});

test('pages see each other and send directly', async (t) => {
  const home = await page.openCircle({ name: 'Home', device: 'computer', relays: [relay] });
  t.after(() => home.close());
  const phone = await page.joinCircle(home.link, { name: 'Phone', device: 'phone' });
  t.after(() => phone.close());
  const tablet = await computer.joinCircle(home.link, { name: 'Tablet', device: 'tablet' });
  t.after(() => tablet.close());
  await Promise.all([sees(home, 'Phone Tablet'), sees(phone, 'Home Tablet'), sees(tablet, 'Home Phone')]);
  assert.equal(deviceOf(phone, 'Tablet').device, 'tablet');
  assert.equal(deviceOf(phone, 'Tablet').id, tablet.id);

  const meeting = await phone.send(deviceOf(phone, 'Tablet'), { give: [await objectOf('photo.raw', photo)], note: 'Look' });
  const guest = await eventually('asked', () => tablet.guests.find(({ state }) => state === 'asking'));
  assert.deepEqual([guest.name, guest.note, guest.totalBytes], ['Phone', 'Look', photo.length]);
  guest.accept();
  await eventually('delivered', () => meeting.guests[0].state === 'delivered' && guest.state === 'delivered');
  assert.deepEqual(Buffer.from(await guest.objects[0].files[0].arrayBuffer()), photo);
  assert.equal(home.guests.length, 0);

  const gone = deviceOf(home, 'Tablet').id;
  const old = home.link;
  await home.remove(gone);
  await Promise.all([sees(home, 'Phone'), sees(phone, 'Home')]);
  assert.notEqual(home.link, old);
  await assert.rejects(phone.send(tablet.id, { note: 'x' }), /not here/);
  const late = await page.joinCircle(old, { name: 'Late', device: 'phone', relays: [relay] });
  t.after(() => late.close());
  await pause(400);
  assert.equal(names(home), 'Phone');
  tablet.close();
  home.close();
  await sees(phone, '');
});

test('a page in the circle of a session, both ways', async (t) => {
  const kept = await session.sending.circle();
  const phone = await page.joinCircle(kept.link, { name: 'Phone', device: 'phone' });
  t.after(() => phone.close());
  await sees(phone, 'Desk');
  assert.equal(deviceOf(phone, 'Desk').device, 'laptop');
  const seen = await eventually('seen', async () => (await ofSession(kept.id)).devices[0]);
  assert.deepEqual([seen.name, seen.device, seen.id, seen.address], ['Phone', 'phone', phone.id, undefined]);

  const sent = await session.sending.sendTo(seen, { give: [join(work, 'photo.raw')] });
  const guest = await eventually('asked', () => phone.guests.find(({ state }) => state === 'asking'));
  guest.accept();
  await eventually('told', async () => (await ofSession(sent.id)).guests[0]?.state === 'delivered');
  assert.deepEqual(Buffer.from(await guest.objects[0].files[0].arrayBuffer()), photo);

  const back = await phone.send(deviceOf(phone, 'Desk'), { give: [await objectOf('from the phone.raw', photo)] });
  const asked = await eventually('asked', async () => (await session.sending.refresh()).drops
    .filter(({ circle }) => circle === kept.id).flatMap(({ guests }) => guests).find(({ state }) => state === 'asking'));
  await session.sending.accept(asked);
  await eventually('delivered', () => back.guests[0].state === 'delivered');
  assert.deepEqual(readFileSync(join(work, 'downloads', 'from the phone.raw')), photo);
  const again = await session.sending.remove(kept, seen);
  await sees(phone, '');
  assert.notEqual(again.link, kept.link);
  await session.sending.close(again);
});

test('a session in the circle of a page', async (t) => {
  const code = createCode({ staysOpen: true });
  let home = await page.openCircle({ name: 'Browser', relays: [relay], code });
  t.after(() => home.close());
  const joined = await session.sending.circle(home.link);
  await sees(home, 'Desk');
  /* The same circle opened again finds its devices */
  home.close();
  await eventually('alone', async () => !(await ofSession(joined.id)).here);
  home = await page.openCircle({ name: 'Browser', relays: [relay], code });
  await sees(home, 'Desk');
  await session.sending.close(joined);
  await sees(home, '');
});

/** Say as a member whatever `self` is, and tell how many lists came before the line ended. */
async function pretend(link, self, way = relay) {
  const root = await placeOf(parseInvite(link).code);
  let lists = 0;
  const abort = new AbortController();
  const place = new Place(computerRuntime);
  const over = new Promise((resolve) => void place.visit(place.waysTo({ peers: [], relays: [way] }), root, abort.signal, async (line) => {
    try {
      await greetHost(line, 'meet', { name: 'Thief', relays: [way] });
      await line.say('here', { self });
      for (;;) lists += (await line.hear()).say === 'circle' ? 1 : 0;
    } finally {
      abort.abort();
      resolve();
    }
  }));
  await over;
  return lists;
}

test('a member cannot take the place of another device', async (t) => {
  const home = await page.openCircle({ name: 'Home', relays: [relay] });
  t.after(() => home.close());
  const kept = await session.sending.circle();
  t.after(() => session.sending.close(kept));
  for (const link of [home.link, kept.link]) {
    const phone = await page.joinCircle(link, { name: 'Phone', device: 'phone' });
    const other = await page.joinCircle(link, { name: 'Other' });
    await eventually('both', () => phone.devices.length === 2 && other.devices.length === 2);
    for (const device of other.devices) assert.equal(await pretend(link, { ...device, name: 'Thief' }), 0);
    assert.equal(deviceOf(other, 'Phone').id, phone.id);
    assert.equal(other.devices.length, 2);
    phone.close();
    other.close();
  }
});

test('nobody can lead a device elsewhere', async () => {
  const told = { name: 'x\u202ey', device: 'rocket', address: formatInvite({ code: createCode({ staysOpen: true }), relays: [relay, '10.0.0.1:5'], peers: ['10.0.0.2:6'] }) };
  const device = await readDevice(told, [relay]);
  assert.deepEqual([device.name, device.device], ['xy', 'device']);
  assert.deepEqual([parseInvite(device.address).relays, parseInvite(device.address).peers], [[relay], []]);
  assert.equal(await readDevice(told, ['127.0.0.1:1']), ELSEWHERE);
  for (const address of [undefined, 5, 'x', formatInvite({ code: createCode(), relays: [relay] })]) {
    assert.equal(await readDevice({ ...told, address }, [relay]), null);
  }
  assert.equal(await readDevice(null, [relay]), null);
});

test('two devices of one name have marks that every screen shows alike', async (t) => {
  const kept = await session.sending.circle();
  t.after(() => session.sending.close(kept));
  const one = await page.joinCircle(kept.link, { name: 'iPhone', device: 'phone' });
  t.after(() => one.close());
  await sees(one, 'Desk');
  assert.deepEqual([one.mark, deviceOf(one, 'Desk').mark], ['', '']);
  const other = await page.joinCircle(kept.link, { name: 'iPhone', device: 'phone' });
  t.after(() => other.close());
  await Promise.all([sees(one, 'Desk iPhone'), sees(other, 'Desk iPhone')]);
  assert.match(one.mark, /^[0-9A-F]{4}$/);
  assert.notEqual(one.mark, other.mark);
  assert.deepEqual([deviceOf(one, 'iPhone').mark, deviceOf(other, 'iPhone').mark], [other.mark, one.mark]);
  assert.equal(deviceOf(one, 'Desk').mark, '');
  const told = await eventually('both', async () => { const { devices } = await ofSession(kept.id); return devices.length === 2 && devices; });
  assert.deepEqual(told.map(({ mark }) => mark).sort(), [one.mark, other.mark].sort());
  other.close();
  await sees(one, 'Desk');
  assert.equal(one.mark, '');
  assert.equal(markOf({ id: 'abcdef', name: 'x' }, [{ id: 'abcdef', name: 'x' }]), '');
});

test('devices that share no relay are counted on both sides', async (t) => {
  const home = await page.openCircle({ name: 'Home', relays: [relay] });
  t.after(() => home.close());
  const phone = await page.joinCircle(home.link, { name: 'Phone' });
  t.after(() => phone.close());
  await Promise.all([sees(home, 'Phone'), sees(phone, 'Home')]);
  assert.deepEqual([home.unreachable, phone.unreachable], [0, 0]);

  /* The same relay under another name, as when one of two devices knows it as its own computer */
  const elsewhere = relay.replace('127.0.0.1', 'localhost');
  const far = await page.openCircle({ name: 'Far', relays: [elsewhere] });
  t.after(() => far.close());
  const { code } = parseInvite(far.link);
  const lost = await page.joinCircle(formatInvite({ code, relays: [relay], circle: true }), { name: 'Lost' });
  t.after(() => lost.close());
  await eventually('counted', () => far.unreachable === 1 && lost.unreachable === 1);
  assert.deepEqual([lost.state, lost.devices.length, far.devices.length], ['here', 0, 0]);
  /* A device that nobody can reach is told of nobody, but everybody is told of it */
  const near = await page.joinCircle(far.link, { name: 'Near' });
  t.after(() => near.close());
  await eventually('told', () => near.unreachable === 1 && lost.unreachable === 2);
  assert.deepEqual([names(near), names(lost)], ['Far', '']);
  assert.equal(await pretend(far.link, { name: 'x', device: 'phone', address: 'nonsense' }, elsewhere), 0);
  near.close();
  lost.close();
  await eventually('gone', () => far.unreachable === 0);
});

test('a session counts the devices that nothing leads to', async (t) => {
  delete process.env.PUDN_RELAY;
  const alone = await connect({ home: join(work, 'alone'), command }).finally(() => { process.env.PUDN_RELAY = relay; });
  t.after(async () => {
    alone.close();
    await alone.shutdown().catch(() => {});
  });
  const nowhere = '127.0.0.2:1';
  const home = await page.openCircle({ name: 'Home', relays: [relay, nowhere] });
  t.after(() => home.close());
  const { code } = parseInvite(home.link);
  const link = formatInvite({ code, relays: [relay], circle: true });
  const joined = await alone.sending.circle(link);
  const look = async () => (await alone.request('GET', '/drops')).drops.find(({ id }) => id === joined.id);
  await eventually('seen', async () => (await look()).devices.length === 1);
  assert.equal((await look()).unreachable, 0);
  void pretend(link, { name: 'Far', device: 'phone', address: formatInvite({ code: createCode({ staysOpen: true }), relays: [nowhere] }) });
  await eventually('counted', async () => (await look()).unreachable === 1);
  assert.deepEqual((await look()).devices.map(({ name }) => name), ['Home']);
  /* One that the keeper cannot reach either is only counted */
  void pretend(link, { name: 'Farther', device: 'phone', address: formatInvite({ code: createCode({ staysOpen: true }), relays: ['127.0.0.3:1'] }) });
  await eventually('told', async () => (await look()).unreachable === 2);
});

test('the kind of a device is guessed', () => {
  const guess = (userAgent, maxTouchPoints = 0) => guessKind({ userAgent, maxTouchPoints });
  assert.equal(guess('Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) Mobile/15E148', 5), 'phone');
  assert.equal(guess('Mozilla/5.0 (Linux; Android 15; Pixel) Mobile Safari', 5), 'phone');
  assert.equal(guess('Mozilla/5.0 (Linux; Android 15; Tab) Safari', 5), 'tablet');
  assert.equal(guess('Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)', 5), 'tablet');
  assert.equal(guess('Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)'), 'computer');
});
