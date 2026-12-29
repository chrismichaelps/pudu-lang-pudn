// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The inspector and the panel's model, with the real package reporting to them.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { after, before, test } from 'node:test';
import { Recording, saveRecording } from '../extension/panel/bridge/recording.js';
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

test('a session object reports without the address that opens its file', () => {
  const info = { id: 'a', state: 'downloading', name: 'n', link: 'pudn://v1/x', streamUrl: 'http://127.0.0.1/secret', path: '/Users/someone/n', totalBytes: 100, doneBytes: 0, blockCount: 4, doneBlocks: 0, uploadedBytes: 0, peersActive: 2, peersKnown: 3 };
  const object = new PudnObject({ watch() {} }, info);
  object.update({ ...info, doneBytes: 50, doneBlocks: 2 });
  const { ledger } = readAll();
  const work = newest(ledger);
  assert.equal(work.progress, 0.5);
  assert.equal(work.down.total, 50);
  assert.equal(createStatus(work).name, 'Downloading');
  assert.doesNotMatch(saveRecording(ledger), /secret|someone/);
  object.emit('removed', object);
  assert.ok(newest(readAll().ledger).isClosed);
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
  new Recording(saveRecording(ledger)).follow((batch) => again.add(batch));
  assert.equal(newest(again).down.total, COUNT * 10);
  assert.ok(newest(again).isWhole);
});

test('a reader that follows gets each report once, and one from another page starts over', () => {
  const report = inspector().begin('download', { name: 'steps' });
  const { ledger, batch } = readAll();
  report('source', { source: 1, kind: 'web', address: 'http://x/' });
  const next = overWire(inspector().read(batch.last, batch.epoch));
  assert.deepEqual(next.events.map(({ event }) => event), ['source']);
  ledger.add(next);
  assert.equal(newest(ledger).sources.size, 1);
  assert.equal(inspector().read(batch.last, 'another').events[0].number, 1);
});

test('reports that make no sense are left out', () => {
  const warn = console.warn;
  let warned = 0;
  console.warn = () => { warned += 1; };
  const ledger = new Ledger();
  ledger.add({ now: 1, events: [
    { number: 1, at: 0, work: 1, event: 'begin', detail: { kind: 'constructor', name: '<b>x' } },
    { number: 2, at: 0, work: 1, event: 'ready', detail: { blocks: 'no' } },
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
