// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The peer in this package against real sessions, relays, web servers, and liars.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { connect as connectTcp, createServer as createTcpServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { connect } from '../../src/node.js';
import { createDescriptor, formatLink, parseLink } from '../../src/format/index.js';
import { MemoryStore, openLink, shareObject } from '../../src/peer/computer.js';
import * as page from '../../src/peer/index.js';

const command = join(dirname(fileURLToPath(import.meta.url)), '../../../native/pudn_sdk/pudn');
const work = mkdtempSync(join(tmpdir(), 'pudn-peer-'));
const movie = randomBytes(5_000_000);
const closing = [];
let session;
let shared;
let relay;

const listen = (server) => new Promise((resolve) => {
  server.listen(0, '127.0.0.1', () => resolve(server.address().port));
  closing.push(() => { server.closeAllConnections?.(); server.close(); });
});

const freePort = async () => {
  const server = createTcpServer();
  const port = await new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server.address().port)));
  await new Promise((resolve) => server.close(resolve));
  return port;
};

/** Serves a folder with byte ranges. `lie` changes what leaves; `asked` counts requests. */
async function serveFolder(root, { ranges = true, lie = (b) => b } = {}) {
  const state = { asked: 0 };
  const port = await listen(createServer((request, reply) => {
    state.asked += 1;
    let bytes;
    try {
      bytes = readFileSync(join(root, decodeURIComponent(new URL(request.url, 'http://x').pathname)));
    } catch {
      return reply.writeHead(404).end();
    }
    const [, from, to] = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? '') ?? [];
    if (from === undefined || !ranges) return reply.writeHead(200, { 'Content-Length': bytes.length }).end(lie(bytes));
    const part = bytes.subarray(Number(from), Number(to) + 1);
    return reply.writeHead(206, { 'Content-Length': part.length, 'Content-Range': `bytes ${from}-${to}/${bytes.length}` }).end(lie(part));
  }));
  return Object.assign(state, { url: `http://127.0.0.1:${port}/` });
}

const only = (link, hints) => formatLink({ ...parseLink(link), peers: [], relays: [], sources: [], ...hints });

before(async () => {
  process.env.PUDN_LOCAL_ONLY = '1';
  process.env.PUDN_NO_DISCOVERY = '1';
  mkdirSync(join(work, 'show/deep'), { recursive: true });
  writeFileSync(join(work, 'show/a clip.webm'), movie);
  writeFileSync(join(work, 'show/deep/notes.txt'), 'hello from a folder');
  writeFileSync(join(work, 'show/empty.txt'), '');
  const port = await freePort();
  const relaying = spawn(command, ['relay', '--port', String(port), '--no-discovery'], { env: { ...process.env, PUDN_LOCAL_ONLY: '1' } });
  closing.push(() => relaying.kill());
  relay = `127.0.0.1:${port}`;
  await new Promise((resolve) => relaying.stdout.once('data', resolve));
  process.env.PUDN_RELAY = relay;
  session = await connect({ home: join(work, 'home'), command });
  shared = await (await session.share(join(work, 'show'), { blockSize: 65536 })).done();
});

after(async () => {
  session?.close();
  await session?.shutdown().catch(() => {});
  for (const close of closing.reverse()) close();
  rmSync(work, { recursive: true, force: true });
});

const contentOf = async (object) => Buffer.concat(await Promise.all(object.files.map(async (f) => Buffer.from(await f.arrayBuffer()))));
const everything = Buffer.concat([movie, Buffer.from('hello from a folder')]);

test('a direct download, whole and in parts', async () => {
  const object = await openLink(only(shared.link, { peers: parseLink(shared.link).peers }));
  const clip = object.files.find((f) => f.name === 'a clip.webm');
  assert.deepEqual(Buffer.from(await clip.arrayBuffer({ start: clip.length - 9 })), movie.subarray(-9));
  assert.ok(object.doneBytes < object.totalBytes / 2, 'only what was asked for');
  let done = 0;
  object.on('done', () => { done += 1; });
  await object.download();
  assert.equal(done, 1);
  assert.equal(object.progress, 1);
  assert.deepEqual((await contentOf(object)).length, everything.length);
  assert.deepEqual(Buffer.from(await clip.arrayBuffer()), movie);
  assert.equal(await object.files.find((f) => f.name === 'notes.txt').text(), 'hello from a folder');
  assert.equal(await object.files.find((f) => f.name === 'empty.txt').text(), '');
  object.close();
});

const hasWebSocket = typeof WebSocket !== 'undefined';

test('through a relay, as a program and as a page', async () => {
  const link = only(shared.link, { relays: [relay] });
  for (const open of [openLink, ...(hasWebSocket ? [page.openLink] : [])]) {
    const object = await open(link);
    const clip = object.files.find((f) => f.name === 'a clip.webm');
    assert.deepEqual(Buffer.from(await clip.arrayBuffer()), movie);
    object.close();
  }
});

test('a page can share, and an ordinary session downloads from it', { skip: !hasWebSocket }, async () => {
  const bytes = randomBytes(900_001);
  const created = await createDescriptor([{ path: 'from page.bin', blob: new Blob([bytes]) }]);
  const host = await page.shareObject(created, { relays: [relay] });
  const object = await session.add(host.link, { to: join(work, 'got') });
  await object.done({ signal: AbortSignal.timeout(30_000) });
  assert.deepEqual(readFileSync(object.path), bytes);
  host.close();
});

test('a download can be shared on while the first holder is gone', async () => {
  const bytes = randomBytes(400_000);
  const created = await createDescriptor([{ path: 'passed on.bin', blob: new Blob([bytes]) }]);
  const first = await shareObject(created, { relays: [relay] });
  const middle = await openLink(first.link);
  await middle.download();
  first.close();
  const host = await middle.share();
  const last = await openLink(first.link);
  assert.deepEqual(Buffer.from(await last.files[0].arrayBuffer()), bytes);
  for (const each of [last, host, middle]) each.close();
});

test('a download is passed on while it is still arriving', async () => {
  const bytes = randomBytes(2_000_000);
  writeFileSync(join(work, 'on the way.bin'), bytes);
  const created = await createDescriptor([{ path: 'on the way.bin', blob: new Blob([bytes]) }], { blockSize: 65536 });
  writeFileSync(join(work, 'on the way.bin.pudn'), created.text);
  const web = await serveFolder(work);
  const middle = await openLink(only(created.link, { sources: [`${web.url}on%20the%20way.bin`] }), { nearby: true });
  const host = await middle.share([relay]);
  const last = await openLink(only(created.link, { relays: [relay] }));
  const all = last.download();
  await new Promise((resolve) => setTimeout(resolve, 300));
  assert.equal(last.doneBytes, 0, 'nothing is there to take yet');
  const began = performance.now();
  await Promise.all([middle.download(), all]);
  assert.ok(performance.now() - began < 2500, 'it hears of new blocks well before the slowest look');
  assert.deepEqual(Buffer.from(await last.files[0].arrayBuffer()), bytes);
  for (const each of [last, host, middle]) each.close();
});

test('a download that is shared on goes on whenever the only relay returns', async () => {
  const port = await freePort();
  const at = `127.0.0.1:${port}`;
  const open = async () => {
    const program = spawn(command, ['relay', '--port', String(port), '--no-discovery'], { env: { ...process.env, PUDN_LOCAL_ONLY: '1' } });
    closing.push(() => program.kill('SIGKILL'));
    await new Promise((resolve) => program.stdout.once('data', resolve));
    return program;
  };
  let program = await open();
  const part = 65536;
  const bytes = randomBytes(8 * part);
  const first = await shareObject(await createDescriptor([{ path: 'returns.bin', blob: new Blob([bytes]) }], { blockSize: part }), { relays: [at] });
  const middle = await openLink(first.link);
  const host = await middle.share([at]);
  const [file] = middle.files;
  for (let round = 0; round < 4; round++) {
    const from = round * part;
    assert.deepEqual(Buffer.from(await file.arrayBuffer({ start: from, end: from + part - 1 })), bytes.subarray(from, from + part));
    program.kill('SIGKILL');
    await new Promise((resolve) => program.once('exit', resolve));
    await new Promise((resolve) => setTimeout(resolve, 1500));
    program = await open();
    const began = performance.now();
    const next = from + 4 * part;
    const late = new Promise((_, reject) => setTimeout(() => reject(new Error(`round ${round}: nothing came for 10 s`)), 10000).unref());
    const got = await Promise.race([file.arrayBuffer({ start: next, end: next + part - 1 }), late]);
    assert.deepEqual(Buffer.from(got), bytes.subarray(next, next + part));
    assert.ok(performance.now() - began < 9500);
  }
  for (const each of [host, middle, first]) each.close();
});

test('a web server alone is enough, for programs and for sessions', async () => {
  writeFileSync(join(work, 'show.pudn'), await shared.descriptor());
  const web = await serveFolder(work);
  const link = only(shared.link, { sources: [`${web.url}show/`] });
  const object = await openLink(link, { nearby: true });
  assert.deepEqual(Buffer.from(await object.files.find((f) => f.name === 'a clip.webm').arrayBuffer()), movie);
  object.close();
  await assert.rejects(openLink(link, { signal: AbortSignal.timeout(500) }), { name: 'TimeoutError' });
  const other = await connect({ home: join(work, 'web home'), command });
  closing.push(() => other.close());
  const got = await other.add(link, { to: join(work, 'web got') });
  await got.done({ signal: AbortSignal.timeout(30_000) });
  assert.deepEqual(readFileSync(join(got.path, 'a clip.webm')), movie);
  assert.equal(readFileSync(join(got.path, 'deep/notes.txt'), 'utf8'), 'hello from a folder');
  assert.ok(parseLink(got.link).sources.length === 1, 'the address stays in the link');
  await other.shutdown();
});

test('a web server that lies is dropped, and an honest source finishes the job', async () => {
  writeFileSync(join(work, 'show.pudn'), await shared.descriptor());
  const liar = await serveFolder(work, { lie: (b) => (b.length > 4096 ? Buffer.alloc(b.length) : b) });
  const { peers } = parseLink(shared.link);
  const object = await openLink(only(shared.link, { peers, sources: [`${liar.url}show/`] }), { nearby: true });
  await object.download();
  assert.deepEqual(Buffer.from(await object.files.find((f) => f.name === 'a clip.webm').arrayBuffer()), movie);
  object.close();
});

test('a single file whose server knows no ranges, one block long', async () => {
  const bytes = randomBytes(10_000);
  writeFileSync(join(work, 'one.bin'), bytes);
  const created = await createDescriptor([{ path: 'one.bin', blob: new Blob([bytes]) }]);
  writeFileSync(join(work, 'one.bin.pudn'), created.text);
  const web = await serveFolder(work, { ranges: false });
  const object = await openLink(`${created.link}&web=${encodeURIComponent(`${web.url}one.bin`)}`, { nearby: true });
  assert.deepEqual(Buffer.from(await object.files[0].arrayBuffer()), bytes);
  object.close();
});

test('peers that talk nonsense, hang up, or say nothing do not stop an honest one', async () => {
  const manners = [
    (socket) => socket.end(),
    () => {},
    (socket) => socket.write(randomBytes(4096)),
    (socket) => socket.write(Buffer.concat([Buffer.from('PSW2'), Buffer.alloc(68)])),
    (socket) => { for (let i = 0; i < 72; i++) setTimeout(() => socket.writable && socket.write('x'), 5 * i); }
  ];
  const peers = [];
  for (const manner of manners) {
    const server = createTcpServer((socket) => { socket.on('error', () => {}); manner(socket); closing.push(() => socket.destroy()); });
    peers.push(`127.0.0.1:${await listen(server)}`);
  }
  const object = await openLink(only(shared.link, { peers: [...peers, ...parseLink(shared.link).peers].slice(0, 8) }));
  await object.download();
  assert.deepEqual(Buffer.from(await object.files.find((f) => f.name === 'a clip.webm').arrayBuffer()), movie);
  object.close();
});

test('a shared object survives callers that talk nonsense, and closing stops new ones', async () => {
  const bytes = randomBytes(200_000);
  const host = await shareObject(await createDescriptor([{ path: 'kept.bin', blob: new Blob([bytes]) }]), { relays: [relay] });
  const root = createHash('sha256').update(`PUDN-RELAY-V1|${parseLink(host.link).merkleRoot}`).digest();
  const [address, port] = relay.split(':');
  for (let i = 0; i < 20; i++) {
    await new Promise((resolve) => {
      const socket = connectTcp(Number(port), address, () => socket.write(Buffer.concat([Buffer.from('PRL2G'), root])));
      socket.once('data', () => { socket.write(randomBytes(72 + i)); socket.end(); resolve(); });
      socket.once('error', resolve);
    });
  }
  const object = await openLink(host.link);
  assert.deepEqual(Buffer.from(await object.files[0].arrayBuffer()), bytes);
  object.close();
  host.close();
  await assert.rejects(openLink(host.link, { signal: AbortSignal.timeout(1500) }));
});

test('closing or giving up ends every wait', async () => {
  const root = '00'.repeat(31) + 'aa';
  const nowhere = `pudn://v1/pudn:obj:v1:sha256-v1:${root}?root=${root}`;
  await assert.rejects(openLink(nowhere), /names no peer/);
  await assert.rejects(openLink(`${nowhere}&relay=${relay}`, { signal: AbortSignal.timeout(300) }), { name: 'TimeoutError' });
  const object = await openLink(shared.link, { store: new MemoryStore() });
  const reading = object.files[0].arrayBuffer({ signal: AbortSignal.abort(new Error('changed my mind')) });
  await assert.rejects(reading, /changed my mind/);
  const waiting = assert.rejects(object.download(), /closed/);
  object.close();
  await waiting;
});
