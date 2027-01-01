// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Drives two real sessions through the client.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { connect, PudnError } from '../../src/node.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-client-'));
const video = randomBytes(3000000);
let relaying;
let seeder;
let viewer;

before(async () => {
  process.env.PUDN_LOCAL_ONLY = '1';
  process.env.PUDN_NO_DISCOVERY = '1';
  process.env.PUDN_DOWNLOADS = join(work, 'downloads');
  mkdirSync(join(work, 'show'));
  writeFileSync(join(work, 'show/clip.webm'), video);
  writeFileSync(join(work, 'show/notes.txt'), 'hello');
  const probe = createServer();
  const port = await new Promise((resolve) => probe.listen(0, '127.0.0.1', () => resolve(probe.address().port)));
  await new Promise((resolve) => probe.close(resolve));
  relaying = spawn(command, ['relay', '--port', String(port), '--no-discovery']);
  await new Promise((resolve) => relaying.stdout.once('data', resolve));
  process.env.PUDN_RELAY = `127.0.0.1:${port}`;
  seeder = await connect({ home: join(work, 'a'), command });
  viewer = await connect({ home: join(work, 'b'), command });
});

after(async () => {
  for (const client of [seeder, viewer]) {
    client?.close();
    await client?.shutdown().catch(() => {});
  }
  relaying?.kill();
  rmSync(work, { recursive: true, force: true });
});

test('connecting without a session is a clear error', async () => {
  await assert.rejects(connect({ home: join(work, 'none'), start: false }), PudnError);
  await assert.rejects(connect({ home: join(work, 'none'), command: join(work, 'missing') }), /could not start/);
});

test('share, stream before completion, select, and finish', async () => {
  const shared = await (await seeder.share(join(work, 'show'), { blockSize: 65536 })).done();
  await seeder.setLimits({ upload: 500000 });
  const seen = [];
  viewer.once('add', () => seen.push('add'));
  const object = await viewer.add(shared.link);
  object.on('metadata', () => seen.push('metadata')).on('progress', () => seen.push('progress')).on('done', () => seen.push('done'));
  await object.ready();
  const [clip, notes] = await object.files();
  assert.equal(clip.name, 'clip.webm');
  const tail = await clip.arrayBuffer({ start: clip.length - 10 });
  assert.deepEqual(Buffer.from(tail), video.subarray(-10));
  assert.ok(!object.isDone);
  await object.select([notes]);
  await object.done();
  assert.equal(object.state, 'partial');
  assert.equal(await notes.text(), 'hello');
  assert.equal(await notes.text({ start: 1, end: 2 }), 'el');
  await seeder.setLimits();
  await object.select();
  await object.done();
  const parts = [];
  for await (const part of clip) parts.push(part);
  assert.deepEqual(Buffer.concat(parts), video);
  assert.deepEqual(readFileSync(join(object.path, 'clip.webm')), video);
  assert.equal(object.progress, 1);
  for (const event of ['add', 'progress', 'done']) assert.ok(seen.includes(event), event);
  assert.equal(await object.descriptor(), await shared.descriptor());
});

test('a download can be labelled, limited, and looked at', async () => {
  const shared = await seeder.list();
  const object = shared.find((one) => one.name === 'show' || one.info.fileCount === 2) ?? shared[0];
  assert.ok(object);
  await seeder.setQueue({ most: 2, patience: 30 });
  await seeder.setUsualGoal({ ratio: 150, seconds: 0 });
  await object.label('film');
  assert.equal(object.info.label, 'film');
  await object.limit({ upload: 200000 });
  assert.equal(object.info.uploadLimit, 200000);
  await object.goal({ ratio: 200, seconds: 0 });
  assert.equal(object.info.ownGoal, true);
  assert.equal(object.info.goalRatio, 200);
  await object.usualGoal();
  assert.equal(object.info.ownGoal, false);
  const details = await object.details();
  assert.equal(details.id, object.id);
  assert.ok(details.folder.length > 0);
  assert.equal(typeof details.map, 'string');
  await object.label('');
  await object.limit();
  await seeder.setUsualGoal();
  await seeder.setQueue();
});

test('a photo is shared without the place it was taken at', async () => {
  const photo = join(work, 'beach.jpg');
  const inside = Buffer.concat([Buffer.from([0xff, 0xd8, 0xff]), Buffer.from('<a exif:GPSLatitude="18,27.5N" model="Camera">')]);
  writeFileSync(photo, inside);
  const shared = await (await seeder.share(photo, { location: 'leave-out' })).done();
  const object = await (await viewer.add(shared.link)).done();
  const got = readFileSync(object.path, 'utf8');
  assert.ok(got.includes('Camera') && !got.includes('18,27'));
  assert.equal(shared.info.cleanedFiles, 1);
  assert.deepEqual(readFileSync(photo), inside);
  await assert.rejects(seeder.share(photo, { location: 'maybe' }), TypeError);
  await object.remove({ deleteData: true });
  await shared.remove();
});

test('refusals carry a reason, and waits end with the object', async () => {
  await assert.rejects(viewer.add('pudn://v1/nope'), (e) => e instanceof PudnError && e.status === 400);
  await assert.rejects(viewer.get('0000000000000000'), (e) => e.status === 404);
  const root = '00'.repeat(31) + 'aa';
  const lost = await viewer.add(`pudn://v1/pudn:obj:v1:sha256-v1:${root}?root=${root}`);
  await assert.rejects(lost.done({ signal: AbortSignal.timeout(200) }), { name: 'TimeoutError' });
  const waiting = assert.rejects(lost.ready(), /removed/);
  await lost.remove();
  await waiting;
  const [object] = await viewer.list();
  const { path } = object;
  await object.remove({ deleteData: true });
  assert.ok(!existsSync(path));
  assert.ok(existsSync(join(work, 'show/clip.webm')));
});

test('people meet, remember each other, and send again without a code', async () => {
  const changes = [];
  viewer.sending.on('change', ({ drops }) => changes.push(...drops.flatMap(({ guests }) => guests.map(({ state }) => state))));
  viewer.watch();
  seeder.watch();
  const waitFor = async (client, met) => {
    for (let tries = 0; tries < 300; tries++) {
      const found = met(await client.sending.refresh());
      if (found) return found;
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(`it never came: ${JSON.stringify(client.sending.board)}`);
  };
  const guestIn = (state) => ({ drops }) => drops.flatMap(({ guests }) => guests).find((guest) => guest.state === state);
  await seeder.sending.introduce('Ana');
  const place = await seeder.sending.open({ give: [join(work, 'show/notes.txt')], note: 'For you', remember: true });
  await viewer.sending.visit(place.link);
  const asking = await waitFor(viewer, guestIn('asking'));
  assert.deepEqual([asking.name, asking.note, asking.items[0].name], ['Ana', 'For you', 'notes.txt']);
  await viewer.sending.accept(asking, { to: join(work, 'given'), remember: true });
  await waitFor(seeder, guestIn('delivered'));
  assert.equal(readFileSync(join(work, 'given/notes.txt'), 'utf8'), 'hello');
  const [friend] = (await viewer.sending.refresh()).contacts;
  const [sent] = await viewer.sending.send([friend], { note: 'Thanks' });
  assert.equal(sent.contact, friend.id);
  const back = await waitFor(seeder, guestIn('asking'));
  await seeder.sending.decline(back);
  await waitFor(viewer, ({ drops }) => drops.find(({ id, state }) => id === sent.id && state === 'declined'));
  assert.ok(changes.includes('asking') && changes.includes('delivered'));
  await viewer.sending.forget(friend);
  assert.equal((await viewer.sending.refresh()).contacts.length, 0);
  await assert.rejects(viewer.sending.visit('0000-0000-0001'), PudnError);
});
