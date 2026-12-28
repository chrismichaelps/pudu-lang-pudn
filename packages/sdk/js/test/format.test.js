// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Checks that this module and the native tools agree byte for byte.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import * as format from '../src/format.js';

const here = dirname(fileURLToPath(import.meta.url));
const pudn = join(here, '../../native/pudn_sdk/pudn');
const fixtures = join(here, '../../../core/test/fixtures');
const work = mkdtempSync(join(tmpdir(), 'pudn-format-'));
const env = { ...process.env, PUDN_HOME: join(work, 'home') };
after(() => rmSync(work, { recursive: true }));

function native(path, ...flags) {
  const out = join(work, 'out.pudn');
  const link = execFileSync(pudn, ['create', path, '-o', out, ...flags], { env }).toString().trim();
  return { link, text: readFileSync(out, 'utf8') };
}

test('native command is built', () => assert.ok(existsSync(pudn), 'run native/pudn_sdk/build.sh first'));

test('descriptors and links match the native ones', async () => {
  const big = Buffer.alloc(200001, (i) => 0);
  for (let i = 0; i < big.length; i++) big[i] = (i * 31 + (i >> 8)) & 255;
  const head = Buffer.from([0, 0, 0, 24, 102, 116, 121, 112, 105, 115, 111, 109]);
  const contents = {
    'a/z.bin': big, 'a.txt': Buffer.from('hi'), 'é/clip.mp4': Buffer.concat([head, big]), 'b/empty': Buffer.alloc(0),
    'song.MP3': Buffer.from('x'), 'Z "q".json': Buffer.from('{}'), 'pic.jpg': Buffer.from([255, 216, 255, 224]),
    '\u{1F600}.txt': Buffer.from('astral'), '\uFF5E.txt': Buffer.from('wide')
  };
  const files = [];
  for (const [path, data] of Object.entries(contents)) {
    const full = join(work, 'folder', path);
    mkdirSync(dirname(full), { recursive: true });
    writeFileSync(full, data);
    files.push({ path, blob: new Blob([data]) });
  }
  const mine = await format.createDescriptor(files, { name: 'folder' });
  const theirs = native(join(work, 'folder'));
  assert.equal(mine.text, theirs.text);
  assert.equal(mine.link, theirs.link);

  writeFileSync(join(work, 'nothing'), '');
  const empty = await format.createDescriptor([{ path: 'nothing', blob: new Blob([]) }]);
  assert.equal(empty.text, native(join(work, 'nothing')).text);
});

test('larger objects use larger blocks and few reads', async () => {
  const data = Buffer.alloc(135 * 1024 * 1024, 7);
  writeFileSync(join(work, 'large'), data);
  const marks = [];
  const mine = await format.createDescriptor([{ path: 'large', blob: new Blob([data]) }], { onProgress: (n) => marks.push(n) });
  assert.equal(mine.descriptor.blockSize, 32768);
  assert.ok(mine.text === native(join(work, 'large')).text);
  assert.equal(marks.at(-1), data.length);
});

test('native signatures verify, and changes are refused', async () => {
  const { text, link } = native(join(work, 'folder'), '--sign');
  const parsed = await format.parseDescriptor(text, format.parseLink(link));
  assert.match(parsed.publisherKey, /^[0-9a-f]{64}$/);
  const renamed = text.replace('"name":"folder"', '"name":"holder"');
  await assert.rejects(format.parseDescriptor(renamed), /signature/);
  await assert.rejects(format.parseDescriptor(renamed, format.parseLink(link)), /not the one/);
  const fixture = readFileSync(join(fixtures, 'portable_signed.pudn'), 'utf8');
  assert.ok((await format.parseDescriptor(fixture)).publisherKey);
});

test('unsafe or inconsistent descriptors are refused', async () => {
  const { descriptor } = await format.createDescriptor([{ path: 'a', blob: new Blob(['one']) }, { path: 'b', blob: new Blob(['two']) }], { name: 'x' });
  const broken = [
    (d) => { d.files[0].path = '../a'; }, (d) => { d.files[0].path = '/a'; }, (d) => { d.files[1].path = 'a'; },
    (d) => { d.files[1].path = 'a/b'; }, (d) => { d.files[1].offset = 0; }, (d) => { d.totalSize = 5; },
    (d) => { d.blocks[0].digestHex = '0'.repeat(64); }, (d) => { d.blocks = []; }, (d) => { d.blockSize = 1; },
    (d) => { d.files[0].mimeType = 'a\r\nb'; }, (d) => { d.objectId = 'x'; }, (d) => { d.formatVersion = 2; },
    (d) => { d.signatureHex = '00'; }, (d) => { d.blocks[0] = null; }, (d) => { d.name = 'a/b'; }
  ];
  for (const change of broken) {
    const copy = structuredClone(descriptor);
    change(copy);
    await assert.rejects(format.parseDescriptor(JSON.stringify(copy)), format.PudnFormatError, change.toString());
  }
  await assert.rejects(format.parseDescriptor('null'), format.PudnFormatError);
  await assert.rejects(format.createDescriptor([{ path: '../x', blob: new Blob([]) }]), format.PudnFormatError);
});

test('links round-trip and reject ambiguity', () => {
  const root = 'ab'.repeat(32);
  const meta = 'cd'.repeat(32);
  const link = format.formatLink({ merkleRoot: root, meta, name: "it's (1) é.mp4", peers: ['1.2.3.4:5', '[::1]:6'], relays: ['relay.example:47790'] });
  const parsed = format.parseLink(link + '&peer=bad&future=1&toString=1');
  assert.deepEqual({ ...parsed }, {
    objectId: format.OBJECT_ID_PREFIX + root, merkleRoot: root, meta, name: "it's (1) é.mp4",
    peers: ['1.2.3.4:5', '[::1]:6'], relays: ['relay.example:47790']
  });
  assert.equal(format.formatLink(parsed), link);
  for (const bad of [link + `&root=${root}`, link.replace('?root=ab', '?root=AB'), link.replace('v1:ab', 'v1:ba'), 'http://x', 'pudn://v1/x']) {
    assert.throws(() => format.parseLink(bad), format.PudnFormatError);
  }
});

test('the web app ships this exact module', () => {
  const copy = readFileSync(join(here, '../../../web/public/pudn-format.js'), 'utf8');
  assert.ok(copy === readFileSync(join(here, '../src/format.js'), 'utf8'), 'run packages/web/sync-format.sh');
});
