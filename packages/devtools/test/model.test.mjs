// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The inspector and the panel's model, with the real package reporting to them.
import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { after, before, test } from 'node:test';
import { Recording, saveRecording } from '../extension/panel/bridge/recording.js';
import { readPolicy } from '../extension/panel/bridge/policy.js';
import { redact } from '../extension/panel/bridge/redact.js';
import { Ledger } from '../extension/panel/model/ledger.js';
import { Meter } from '../extension/panel/model/meter.js';
import { createStatus } from '../extension/panel/model/status.js';
import * as format from '../extension/panel/parts/format.js';
import { openLink, shareObject } from '../../sdk/js/src/peer/computer.js';
import { createDescriptor } from '../../sdk/js/src/format/index.js';
import { PudnObject } from '../../sdk/js/src/session/object.js';
import { makeWorld } from './support/world.mjs';

const NAME = Symbol.for('pudn.inspector');
let world;

before(async () => {
  globalThis.document = new EventTarget();
  (0, eval)(readFileSync(new URL('../extension/page/inspector.js', import.meta.url), 'utf8'));
  world = await makeWorld(2_000_000);
});
after(() => world.close());

const inspector = () => globalThis[NAME];
const overWire = (value) => JSON.parse(JSON.stringify(value));

/** Reads everything there is, in as many turns as it takes. */
function readAll(ledger = new Ledger(), from = { last: 0, epoch: '' }) {
  let batch = from;
  do {
    batch = overWire(inspector().read(batch.last, batch.epoch));
    ledger.add(batch);
  } while (batch.more);
  return { ledger, batch };
}
/** All of it as a recording holds it. */
const whole = () => {
  const batch = overWire(inspector().read(0, ''));
  for (let next = batch; next.more;) {
    next = overWire(inspector().read(next.last, next.epoch));
    batch.events.push(...next.events);
  }
  return batch;
};
const newest = (ledger) => [...ledger.works.values()].at(-1);

test('a share and a download through a relay, seen from both ends', async () => {
  const blob = new Blob([crypto.getRandomValues(new Uint8Array(60_000)), new Uint8Array(500_000)]);
  const host = await shareObject(await createDescriptor([{ path: 'both.bin', blob }], { blockSize: 65536 }), { relays: [world.relay] });
  const object = await openLink(host.link);
  await object.download();
  object.close();
  await new Promise((resolve) => setTimeout(resolve, 100));
  const { ledger } = readAll();
  const [share, download] = [...ledger.works.values()];
  assert.equal(share.kind, 'share');
  assert.equal(createStatus(share).name, 'Sharing');
  assert.equal(share.up.total, 560_000);
  assert.equal([...share.callers.values()][0].left, true);
  assert.equal(download.name, 'both.bin');
  assert.ok(download.isWhole);
  assert.equal(createStatus(download).name, 'Closed');
  assert.equal(download.down.total, 560_000);
  assert.ok(download.requests.every(({ result, from, to }) => result === 'kept' && to >= from));
  assert.equal(download.openCount, 0);
  const [source] = download.sources.values();
  assert.deepEqual([source.kind, source.address, source.has], ['relay', world.relay, download.blocks.length]);
  host.close();
  assert.ok(readAll().ledger.works.get(share.id).isClosed);
});

test('a download that is passed on is one object with traffic both ways', async () => {
  const blob = new Blob([randomBytes(200_000)]);
  const first = await shareObject(await createDescriptor([{ path: 'on.bin', blob }], { blockSize: 65536 }), { relays: [world.relay] });
  const middle = await openLink(first.link);
  await middle.download();
  first.close();
  await middle.share();
  const last = await openLink(first.link);
  await last.download();
  const works = [...readAll().ledger.works.values()].filter(({ name }) => name === 'on.bin');
  assert.deepEqual(works.map(({ kind }) => kind), ['share', 'download', 'download']);
  assert.equal(works[1].down.total, 200_000);
  assert.equal(works[1].up.total, 200_000);
  assert.equal(works[1].listeners, 1);
  for (const each of [last, middle]) each.close();
});

test('a session object reports without the address that opens its file', () => {
  const info = { id: 'a', state: 'downloading', name: 'n', link: 'pudn://v1/x', streamUrl: 'http://127.0.0.1/secret', path: '/Users/someone/n', totalBytes: 100, doneBytes: 0, blockCount: 4, doneBlocks: 0, uploadedBytes: 0, peersActive: 2, peersKnown: 3 };
  const object = new PudnObject({ watch() {} }, info);
  object.update({ ...info, doneBytes: 50, doneBlocks: 2 });
  const { ledger } = readAll();
  const work = newest(ledger);
  assert.equal(work.progress, 0.5);
  assert.equal(work.down.total, 50);
  assert.equal(createStatus(work).name, 'Downloading');
  assert.doesNotMatch(saveRecording(whole()), /secret|someone/);
  object.emit('removed', object);
  assert.ok(newest(readAll().ledger).isClosed);
});

test('an engine tells its blocks, what it is busy with, and which blocks it lost again', () => {
  const at = (number, event, detail) => ({ number, at: number, work: 1, event, detail });
  const start = [
    at(0, 'begin', { kind: 'engine', root: '', link: '', name: 'film' }),
    at(0, 'source', { source: 1, kind: 'peer', address: '10.0.0.7:1' }),
    at(0, 'ready', { name: 'film', root: 'abc', link: 'pudn://v1/abc', size: 40, signed: null, blocks: [[10, 4]], held: [[0, 1]], files: [] }),
    at(0, 'state', { info: { state: 'downloading', error: '', downloaded: true } })
  ];
  const before = { 1: { origins: [[0, 1], [1, 1], [0, 2]], sources: { 1: { answers: 1, bytes: 10, spare: 0, forged: 0, failed: 0, checking: 1 } }, states: { 1: ['connect', { source: 1, others: 0, has: 0 }] }, callers: {}, gone: null, info: null } };
  const ledger = new Ledger();
  ledger.add({ now: 5, before, events: start });
  const work = newest(ledger);
  assert.deepEqual([work.root, work.link, work.here, work.hereBytes, work.down.total, work.connected], ['abc', 'pudn://v1/abc', 2, 20, 10, 1]);
  assert.equal(createStatus(work).name, 'Downloading');
  ledger.add({ now: 9, events: [at(6, 'ask', { source: 1, index: 2, window: 4 }), at(7, 'answer', { source: 1, index: 2, bytes: 10, checking: 0.1, result: 'kept' }), at(8, 'dropped', { index: 0 }), at(9, 'rest', { source: 1 })] });
  assert.deepEqual([work.here, work.hereBytes, work.sources.get(1).state], [2, 20, 'closed']);
  ledger.add({ now: 12, events: [start[2], at(12, 'state', { info: { state: 'seeding', error: '', downloaded: true } })] });
  assert.equal(work.here, 1, 'a new description starts the count over');
  assert.equal(createStatus(work).name, 'Sharing');
  assert.ok(work.asks);
  assert.equal(work.sources.get(1).has, 2, 'a source has at least what it gave');
  assert.equal(work.requestsIn(0, 12).length, 1);
  const text = saveRecording(redact({ now: 12, before, events: [...start, at(8, 'dropped', { index: 0 }), at(9, 'rest', { source: 1 })] }));
  assert.doesNotMatch(text, /film|abc|10\.0/);
  assert.match(text, /dropped/);
});

test('a long download keeps its totals after its first reports are let go', () => {
  const COUNT = 30_000;
  const report = inspector().begin('download', { root: 'r', name: 'long' });
  report('source', { source: 1, kind: 'web', address: 'http://x/' });
  report('ready', { name: 'long', size: COUNT * 10, signed: null, held: [], files: [], blocks: new Array(COUNT).fill(10) });
  report('connect', { source: 1, others: 0, has: COUNT });
  for (let index = 0; index < COUNT; index++) {
    report('ask', { source: 1, index, window: 4 });
    report('answer', { source: 1, index, bytes: 10, checking: 0, result: 'kept' });
  }
  const { ledger } = readAll();
  const work = newest(ledger);
  assert.ok(work.isWhole);
  assert.equal(work.down.total, COUNT * 10);
  assert.equal(work.sum('answers'), COUNT);
  assert.equal(work.connected, 1);
  const again = new Ledger();
  new Recording(saveRecording(whole())).follow((batch) => again.add(batch));
  assert.equal(newest(again).down.total, COUNT * 10);
  assert.ok(newest(again).isWhole);
});

test('a recording without names holds none, and still adds up', () => {
  const report = inspector().begin('download', { root: 'SECRET', name: 'SECRET', link: 'pudn://SECRET' });
  report('source', { source: 1, kind: 'web', address: 'http://SECRET/' });
  report('ready', { name: 'SECRET', size: 20, signed: 'SECRET', held: [], files: [{ path: 'SECRET', offset: 0, length: 20 }], blocks: [10, 10] });
  report('answer', { source: 1, index: 0, bytes: 10, checking: 0, result: 'kept' });
  report('lost', { source: 1, reason: 'SECRET', last: false });
  report('something', { new: 'SECRET' });
  inspector().covers(3, ['/SECRET.png']);
  const text = saveRecording(redact(whole()));
  assert.doesNotMatch(text, /SECRET|127\.0\.0\.1|film|both\.bin/);
  const ledger = new Ledger();
  new Recording(text).follow((batch) => ledger.add(batch));
  assert.equal(newest(ledger).progress, 0.5);
  assert.deepEqual(ledger.cover, { files: 3, plain: ['File 1'] });
});

test('the policy of an organisation is followed, and one that cannot be read allows nothing', async () => {
  const under = async (get) => {
    globalThis.chrome = { storage: { managed: { get } } };
    const policy = await readPolicy();
    delete globalThis.chrome;
    return policy;
  };
  const [all, some, none] = [{ full: true, redacted: true }, { full: false, redacted: true }, { full: false, redacted: false }];
  assert.deepEqual(await readPolicy(), all);
  assert.deepEqual(await under(async () => ({})), all);
  assert.deepEqual(await under(async () => ({ recordings: 'redacted' })), some);
  for (const recordings of ['off', 'nonsense', 'constructor', null]) assert.deepEqual(await under(async () => ({ recordings })), none);
  assert.deepEqual(await under(async () => { throw new Error('unreadable'); }), none);
});

test('a million blocks, a thousand objects and a reader that falls behind', () => {
  const COUNT = 1_000_000;
  const report = inspector().begin('download', { root: 'm', name: 'million' });
  for (let source = 1; source <= 64; source++) report('source', { source, kind: 'web', address: `http://${source}/` });
  report('ready', { name: 'million', size: COUNT * 65536, signed: null, held: [], files: [], blocks: new Array(COUNT).fill(65536) });
  const { ledger, batch } = readAll();
  assert.ok(JSON.stringify(batch).length < 5_000_000);
  for (let index = 0; index < COUNT / 10; index++) report('answer', { source: index % 64 + 1, index, bytes: 65536, checking: 0, result: 'kept' });
  const late = overWire(inspector().read(batch.last, batch.epoch));
  assert.ok(late.fresh, 'reports it never saw are gone, so it starts over');
  const began = performance.now();
  const { ledger: again } = readAll();
  assert.ok(performance.now() - began < 3000);
  assert.equal(newest(again).here, COUNT / 10);
  assert.equal(newest(again).down.total, COUNT / 10 * 65536);
  assert.equal(newest(ledger).here, 0);
  for (let i = 0; i < 3000; i++) {
    const each = inspector().begin('download', { name: `object ${i}` });
    each('ready', { name: `object ${i}`, size: 1, signed: null, held: [0], files: [], blocks: [1] });
    each('close');
  }
  const { ledger: many } = readAll();
  assert.ok(many.works.size <= 2000);
  assert.ok([...many.works.values()].some(({ name }) => name === 'million'), 'a work that runs is never dropped');
});

test('peers that left are added up', () => {
  const report = inspector().begin('share', { name: 'busy' });
  report('ready', { name: 'busy', size: 10, signed: null, held: [0], files: [], blocks: [10] });
  for (let caller = 1; caller <= 9000; caller++) {
    report('caller', { caller });
    report('sent', { caller, index: 0, bytes: 10 });
    report('left', { caller });
  }
  const work = newest(readAll().ledger);
  assert.equal(work.up.total, 90_000);
  assert.ok(work.callers.size <= 500);
  assert.equal(work.gone.count + work.callers.size, 9000);
  assert.equal(work.listeners, 0);
});

test('a reader that follows gets each report once, and one from another page starts over', () => {
  const report = inspector().begin('download', { name: 'steps' });
  const { ledger, batch } = readAll();
  report('source', { source: 1, kind: 'web', address: 'http://x/' });
  const next = overWire(inspector().read(batch.last, batch.epoch));
  assert.deepEqual(next.events.map(({ event }) => event), ['source']);
  ledger.add(next);
  assert.equal(newest(ledger).sources.size, 1);
  assert.ok(inspector().read(batch.last, 'another').fresh);
  assert.ok(!inspector().read(batch.last, batch.epoch).fresh);
});

test('reports that make no sense are left out', () => {
  const warn = console.warn;
  let warned = 0;
  console.warn = () => { warned += 1; };
  const ledger = new Ledger();
  ledger.add({ now: 1, events: [
    { number: 1, at: 0, work: 1, event: 'begin', detail: { kind: 'constructor', name: '<b>x' } },
    { number: 2, at: 0, work: 1, event: 'ready', detail: { blocks: 5 } },
    { number: 3, at: 0, work: 1, event: 'toString', detail: null },
    { number: 4, at: 0, work: 9, event: 'ask', detail: {} },
    { number: 5, at: 0, work: 1, event: 'source', detail: { source: 1, kind: 'web', address: 'here' } }
  ] });
  console.warn = warn;
  assert.equal(warned, 1);
  assert.equal(ledger.works.get(1).sources.get(1).address, 'here');
  assert.throws(() => new Recording('{"format":"other"}'), /not a PUDN recording/);
});

test('speeds and words', () => {
  const meter = new Meter();
  for (let at = 0; at < 6000; at += 100) meter.add(at, 100);
  assert.equal(meter.rate(6000), 1000);
  assert.equal(meter.rate(60_000), 0);
  assert.ok(meter.series(0, 6000).every(({ rate }) => rate === 1000));
  assert.deepEqual([format.bytes(999), format.bytes(999_999), format.bytes(1_500_000)], ['999 B', '1.0 MB', '1.5 MB']);
  assert.deepEqual([format.percent(0), format.percent(0.9999), format.percent(1)], ['0.0%', '99%', '100%']);
  assert.deepEqual([format.delay(0.25), format.delay(12), format.span(61)], ['250 \u00b5s', '12 ms', '1 min 1 s']);
});
