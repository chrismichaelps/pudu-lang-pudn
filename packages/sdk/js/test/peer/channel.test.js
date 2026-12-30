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
import { noticeBeats, parseChannelLink, placeOfChannel, readNotice, verifyNotice } from '../../src/format/index.js';
import { connect } from '../../src/node.js';
import * as computer from '../../src/peer/computer.js';
import * as page from '../../src/peer/index.js';
import { readChannel as readFrom } from '../../src/peer/channel/read.js';
import { computerRuntime } from '../../src/peer/runtime/computer.js';
import { acceptChannel } from '../../src/peer/wire/channel.js';
import { MESSAGE } from '../../src/peer/wire/kinds.js';
import { Channels } from '../../src/session/channels.js';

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

/** Two ends of a connection within this program. */
function pipes() {
  const [up, down] = [new TransformStream(), new TransformStream()];
  const end = (input, output) => {
    const writer = output.writable.getWriter();
    const reader = input.readable.getReader();
    writer.closed.catch(() => {});
    const close = () => { writer.close().catch(() => {}); reader.cancel().catch(() => {}); };
    return {
      write: (bytes) => { writer.write(bytes).catch(() => {}); return Promise.resolve(); },
      close,
      async *[Symbol.asyncIterator]() {
        for (;;) {
          const { done, value } = await reader.read();
          if (done) return;
          yield value;
        }
      }
    };
  };
  return [end(down, up), end(up, down)];
}

/** Somebody who answers each caller with what `tell` makes of the notice they were shown. */
const answering = (root, tell) => async () => {
  const [here, there] = pipes();
  acceptChannel(there, root, computerRuntime.aead).then(async (session) => {
    const { body } = await session.receive();
    await session.send(MESSAGE.NOTE, Uint8Array.from([...new Uint8Array(16), ...tell(body.subarray(16))]));
  }).catch(() => {});
  return here;
};
const silent = async () => pipes()[0];

test('only somebody who knows no less confirms, and nobody holds the others up', async () => {
  const { key } = await owner.channels.open('Asked', join(work, 'one.txt'));
  const { link } = await until(owner, key, 'current', 'one.txt');
  const old = (await page.readChannel(link)).seen;
  await owner.channels.publish(key, join(work, 'two.txt'));
  const { number } = await until(owner, key, 'current', 'two.txt');
  const { seen } = await page.readChannel(link, { seen: old });
  assert.equal(readNotice(seen).number, number);

  const root = await placeOfChannel(key);
  const text = `pudn://channel/v1/${key}?peer=127.0.0.1:1&peer=127.0.0.1:2`;
  const among = (...ways) => {
    const next = new Map([['127.0.0.1:1', ways[0]], ['127.0.0.1:2', ways[1] ?? ways[0]]]);
    return { ...computerRuntime, canDial: true, dialPeer: (peer) => next.get(peer)() };
  };
  const ask = async (ways, options) => {
    const start = Date.now();
    const news = await readFrom(among(...ways), text, options);
    return { ...news, took: Date.now() - start };
  };

  const echo = await ask([answering(root, (shown) => shown)], { seen, seconds: 1 });
  assert.deepEqual([echo.confirmed, echo.number], [false, number]);
  const behind = await ask([answering(root, () => old)], { seen, seconds: 1 });
  assert.deepEqual([behind.confirmed, behind.number], [false, number]);
  const one = await ask([answering(root, () => old), answering(root, () => seen)], { seen, seconds: 10 });
  assert.deepEqual([one.confirmed, one.number], [true, number]);

  const quick = await ask([silent, answering(root, () => seen)], { seconds: 10 });
  assert.deepEqual([quick.confirmed, quick.number], [true, number]);
  assert.ok(quick.took < 5000, `${quick.took} ms`);
  const start = Date.now();
  await assert.rejects(readFrom(among(silent), text, { seconds: 1 }), /nobody/);
  await assert.rejects(readFrom(among(silent), text, { signal: AbortSignal.timeout(300) }), { name: 'TimeoutError' });
  assert.ok(Date.now() - start < 5000);
});

test('what may be taken is said clearly or refused', async () => {
  const asked = [];
  const channels = new Channels({ request: async (method, path, body) => { asked.push(body); return {}; } });
  for (const take of ['1000', '', null, NaN, -1, 1.5, {}, [5]]) {
    await assert.rejects(channels.follow('link', { take }), undefined, String(take));
    await assert.rejects(channels.change('key', { take }), undefined, String(take));
  }
  assert.equal(asked.length, 0);
  for (const take of [undefined, false, 0, 1000, true, Infinity]) await channels.follow('link', { take });
  assert.deepEqual(asked.map(({ get, mostBytes }) => [get, mostBytes]),
    [[undefined, undefined], [false, undefined], [false, undefined], [true, 1000], [true, 0], [true, 0]]);
});
