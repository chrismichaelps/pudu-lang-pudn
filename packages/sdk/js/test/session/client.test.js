// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Drives two real sessions through the client.
import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { connect, PudnError } from '../../src/node.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-client-'));
const video = randomBytes(3000000);
let seeder;
let viewer;

before(async () => {
  process.env.PUDN_LOCAL_ONLY = '1';
  process.env.PUDN_NO_DISCOVERY = '1';
  process.env.PUDN_DOWNLOADS = join(work, 'downloads');
  mkdirSync(join(work, 'show'));
  writeFileSync(join(work, 'show/clip.webm'), video);
  writeFileSync(join(work, 'show/notes.txt'), 'hello');
  seeder = await connect({ home: join(work, 'a'), command });
  viewer = await connect({ home: join(work, 'b'), command });
});

after(async () => {
  for (const client of [seeder, viewer]) {
    client?.close();
    await client?.shutdown().catch(() => {});
  }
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
