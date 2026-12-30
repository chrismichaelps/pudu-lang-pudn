// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Channels, published and followed by sessions and read by programs and pages.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { noticeBeats, parseChannelLink, readNotice, verifyNotice } from '../../src/format/index.js';
import { connect } from '../../src/node.js';
import * as computer from '../../src/peer/computer.js';
import * as page from '../../src/peer/index.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-channel-'));
let relaying;
let owner;
let reader;

async function until(client, key, state, title, here = false) {
  for (let tries = 0; tries < 400; tries++) {
    const found = (await client.channels.refresh()).find((one) => one.key === key);
    if (found?.state === state && (!title || found.title === title) && (!here || found.object)) return found;
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  throw new Error(`the channel never was ${state} ${title ?? ''}: ${JSON.stringify(client.channels.list)}`);
}

before(async () => {
  const probe = createServer();
  const port = await new Promise((resolve) => probe.listen(0, '127.0.0.1', () => resolve(probe.address().port)));
  await new Promise((resolve) => probe.close(resolve));
  Object.assign(process.env, { PUDN_LOCAL_ONLY: '1', PUDN_NO_DISCOVERY: '1', PUDN_DOWNLOADS: join(work, 'downloads') });
  relaying = spawn(command, ['relay', '--port', String(port), '--no-discovery']);
  await new Promise((resolve) => relaying.stdout.once('data', resolve));
  process.env.PUDN_RELAY = `127.0.0.1:${port}`;
  writeFileSync(join(work, 'one.txt'), 'the first');
  writeFileSync(join(work, 'two.txt'), 'the second');
  owner = await connect({ home: join(work, 'owner'), command });
  reader = await connect({ home: join(work, 'reader'), command });
});

after(async () => {
  for (const client of [owner, reader]) {
    client?.close();
    await client?.shutdown().catch(() => {});
  }
  relaying?.kill();
  rmSync(work, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
});

test('one link leads to whatever is current', async () => {
  const { key } = await owner.channels.open('News', join(work, 'one.txt'));
  const { link } = await until(owner, key, 'current', 'one.txt');
  await reader.channels.follow(link, { to: join(work, 'taken') });
  await until(reader, key, 'current', 'one.txt');

  const first = await page.readChannel(link);
  assert.deepEqual([first.state, first.name, first.title, first.confirmed], ['current', 'News', 'one.txt', true]);
  const opened = await page.openLink(first.link);
  assert.equal(await opened.files[0].text(), 'the first');
  opened.close();

  await owner.channels.publish(key, join(work, 'two.txt'));
  await until(owner, key, 'current', 'two.txt');
  const direct = await computer.readChannel(link, { seen: first.seen });
  assert.equal(direct.title, 'two.txt');
  assert.ok(direct.number > first.number);
  await reader.channels.check(key);
  const { object } = await until(reader, key, 'current', 'two.txt', true);
  await (await reader.get(object)).done();
  assert.ok(existsSync(join(work, 'taken', 'two.txt')));

  await assert.rejects(owner.channels.forget(key));
  await owner.channels.withdraw(key);
  let gone = await page.readChannel(link, { seen: direct.seen });
  /* The one who answers may not have heard of it, but not for long */
  for (const start = Date.now(); gone.state === 'current' && Date.now() - start < 20000;) gone = await page.readChannel(link, { seen: gone.seen });
  assert.deepEqual([gone.state, gone.link], ['withdrawn', undefined]);
  await owner.channels.end(key);
  await until(reader, key, 'ended');
  assert.equal((await page.readChannel(link)).state, 'ended');
  await assert.rejects(owner.channels.publish(key, join(work, 'one.txt')));
  assert.deepEqual(await owner.channels.forget(key), { ok: true });
});

test('a notice of the engine is judged the same here', async () => {
  const { key } = await owner.channels.open('Judged', join(work, 'one.txt'));
  const { link, number } = await until(owner, key, 'current');
  const { seen } = await page.readChannel(link);
  assert.equal((await verifyNotice(seen, key)).number, number);
  assert.equal(noticeBeats(seen, seen), false);
  for (let at = 0; at < seen.length; at++) {
    const changed = Uint8Array.from(seen);
    changed[at] ^= 1 << (at % 8);
    await assert.rejects(verifyNotice(changed, key), undefined, `byte ${at}`);
    assert.throws(() => readNotice(seen.subarray(0, at)));
  }
  /* Whoever knew more yesterday is not shown less today */
  const later = link.replace(/at=\d+/, `at=${number + 1}`);
  await assert.rejects(page.readChannel(later, { seconds: 2 }), (error) => /nobody/.test(error.message) && /older/.test(error.cause.message));
  const secret = await owner.channels.secret(key);
  assert.match(secret, /^[0-9a-f]{64}$/);
  assert.ok(!JSON.stringify(await owner.channels.refresh()).includes(secret));
  await assert.rejects(reader.channels.secret(key));
});

test('only the link of a channel is taken for one', () => {
  const key = 'ab'.repeat(32);
  assert.deepEqual(parseChannelLink(`https://a.example/#channel/v1/${key}?at=7&name=A%20b&relay=a.example:1&relay=bad&x=1`),
    { key, at: 7, name: 'A b', relays: ['a.example:1'], peers: [] });
  for (const text of [undefined, '', 'pudn://channel/v1/12', `pudn://channel/v1/${key}0`, `pudn://channel/v1/${key.toUpperCase()}`, `pudn://v1/${key}`]) {
    assert.throws(() => parseChannelLink(text), /channel/);
  }
});
