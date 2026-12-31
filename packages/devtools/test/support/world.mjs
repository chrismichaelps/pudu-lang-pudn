// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Pages, a relay and web servers for the tools to look at.
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { createServer } from 'node:http';
import { createServer as createTcpServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createDescriptor, formatLink } from '../../../sdk/js/src/format/index.js';

const here = dirname(fileURLToPath(import.meta.url));
const sdk = join(here, '../../../sdk');
export const BLOCK_BYTES = 65536;
const TYPES = { js: 'text/javascript', html: 'text/html', css: 'text/css', png: 'image/png' };

const pageOf = (script) => `<!DOCTYPE html><title>A page</title><a href="pudn://v1/x">A link</a><script type="module">
  import { openLink, shareObject } from '/sdk/src/peer/index.js';
  import { createDescriptor } from '/sdk/src/format/index.js';
  ${script}
</script>`;

/** Serves files with byte ranges. `wait` slows each answer, and `lie` changes what leaves. */
const serveFiles = (files, { wait = 0, lie = (bytes) => bytes } = {}) => createServer((request, reply) => {
  const bytes = files(new URL(request.url, 'http://x').pathname);
  const headers = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Headers': 'Range', 'Cache-Control': 'no-store' };
  if (request.method === 'OPTIONS') return reply.writeHead(204, headers).end();
  if (!bytes) return reply.writeHead(404, headers).end();
  const [, from, to] = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? '') ?? [];
  headers['Content-Type'] = TYPES[request.url.split('.').pop()] ?? 'text/html';
  return setTimeout(() => {
    if (from === undefined) return reply.writeHead(200, headers).end(bytes);
    return reply.writeHead(206, { ...headers, 'Content-Range': `bytes ${from}-${to}/${bytes.length}` }).end(lie(bytes.subarray(Number(from), Number(to) + 1)));
  }, wait);
});

export async function makeWorld(size = 6_000_000) {
  const folder = mkdtempSync(join(tmpdir(), 'pudn-devtools-'));
  const closing = [];
  const listen = async (server) => {
    await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
    closing.push(() => { server.closeAllConnections?.(); server.close(); });
    return server.address().port;
  };
  const free = createTcpServer();
  const relayPort = await listen(free);
  free.close();
  const relay = `127.0.0.1:${relayPort}`;
  const relaying = spawn(join(sdk, 'native/pudn_sdk/pudn'), ['relay', '--port', String(relayPort), '--no-discovery'], { env: { ...process.env, PUDN_LOCAL_ONLY: '1' } });
  closing.push(() => relaying.kill());
  await new Promise((resolve, reject) => { relaying.stdout.once('data', resolve); relaying.once('error', reject); });

  const film = randomBytes(size);
  const created = await createDescriptor([{ path: 'film.bin', blob: new Blob([film]) }], { blockSize: BLOCK_BYTES });
  const { text } = created;
  const stored = (path) => ({ '/film.bin': film, '/film.bin.pudn': Buffer.from(text) })[path];
  const honest = `http://127.0.0.1:${await listen(serveFiles(stored, { wait: 25 }))}/film.bin`;
  const slow = `http://127.0.0.1:${await listen(serveFiles(stored, { wait: 160 }))}/film.bin`;
  const liar = `http://127.0.0.1:${await listen(serveFiles(stored, { wait: 60, lie: (bytes) => Buffer.alloc(bytes.length) }))}/film.bin`;
  const link = (hints) => formatLink({ merkleRoot: created.descriptor.merkleRoot, meta: null, name: 'film.bin', peers: [], relays: [], sources: [], ...hints });

  const pages = {
    '/plain.html': '<!DOCTYPE html><title>Plain</title><link rel="icon" href="data:,"><p>Nothing here.',
    '/link.html': '<!DOCTYPE html><title>Links</title><a href="pudn://v1/x">One</a>',
    '/share.html': pageOf(`const blob = new Blob([crypto.getRandomValues(new Uint8Array(60000)), new Uint8Array(3000000)]);
      window.host = await shareObject(await createDescriptor([{ path: 'shared.bin', blob }]), { relays: ['${relay}'] }); document.title = 'Shared';`),
    '/download.html': pageOf(`const object = window.object = await openLink(${JSON.stringify(link({ sources: [honest, slow, liar] }))});
      const reader = object.files[0].stream({ start: 3000000, end: 3300000 }); await new Response(await reader).arrayBuffer();
      await object.download(); document.title = 'Done';`)
  };
  pages['/many.html'] = `<!DOCTYPE html><title>Many</title><script type="module">
    const inspector = globalThis[Symbol.for('pudn.inspector')];
    for (let i = 0; i < 1000; i++) {
      const each = inspector.begin('download', { name: 'object ' + i, root: 'r' + i });
      each('source', { source: 1, kind: 'relay', address: 'relay.example:443' });
      each('ready', { name: 'object ' + i, size: 4000, signed: null, held: [0, 1], files: [], blocks: [1000, 1000, 1000, 1000] });
      each('connect', { source: 1, others: 0, has: 4 });
    }
    const COUNT = 1000000;
    const report = inspector.begin('download', { name: 'the large one', root: 'large' });
    for (let source = 1; source <= 64; source++) report('source', { source, kind: source % 3 ? 'web' : 'relay', address: source % 3 ? 'https://mirror-' + source + '.example/film' : 'relay-' + source + '.example:443' });
    report('ready', { name: 'the large one', size: COUNT * 65536, signed: null, held: [], blocks: new Array(COUNT).fill(65536), files: Array.from({ length: 20000 }, (_, i) => ({ path: 'folder/file ' + i, offset: i * 50 * 65536, length: 50 * 65536 })) });
    for (let source = 1; source <= 64; source++) report('connect', { source, others: 0, has: COUNT });
    let index = 0;
    setInterval(() => {
      for (let i = 0; i < 20; i++) {
        const [source, at] = [index % 64 + 1, index++];
        report('ask', { source, index: at, window: 8 });
        setTimeout(() => report('answer', { source, index: at, bytes: 65536, checking: 0.1, result: at % 40 ? 'kept' : 'spare' }), 50 + source * 5);
      }
    }, 20);
  </script>`;
  /* A site whose worker tells what it did with each block: three before anyone asked, and one a moment later */
  pages['/told.html'] = `<!DOCTYPE html><title>A site</title><link rel="icon" href="data:,"><script>
    fetch('/link.html').then((answer) => answer.text());
    caches.open('pudn-pages-2').then(() => navigator.serviceWorker.register('/told.js', { scope: '/told' }));
  </script>`;
  pages['/told.js'] = `
    const now = () => performance.timeOrigin + performance.now();
    const blocks = [0, 1, 2, 3].map((index) => ({ index, offset: index * 1000, length: 1000, digestHex: 'd' + index }));
    self.addEventListener('install', () => self.skipWaiting());
    self.addEventListener('activate', (event) => event.waitUntil(self.clients.claim()));
    const asked = new Set();
    self.addEventListener('message', ({ data, source, ports: [port] }) => {
      if (!data.watch) return;
      if (asked.has(source.id)) return port.postMessage([]);
      asked.add(source.id);
      const path = '/told.html';
      const at = now();
      port.postMessage([{ path, at: at - 400, object: { blocks, totalSize: 4000, merkleRoot: 'r' } }, ...[0, 1, 2].map((index) => ({ path, at: at - 300 + index * 100, index, kept: index === 0 }))]);
      setTimeout(() => port.postMessage([{ path, at: now(), index: 3, kept: false }]), 2500);
    });`;
  /* An app's page, which holds the panel in a frame and does for it what only an app may do */
  pages['/app.html'] = `<!DOCTYPE html><title>App</title><script>
    const told = (since) => JSON.stringify({ version: 1, epoch: 'e', fresh: since === 0, now: 9, last: 9, more: false, before: {}, events: since > 0 ? [] : [1, 2].flatMap((work) => [
      { at: 0, work, event: 'begin', detail: { kind: 'engine', root: 'root' + work, link: '', name: 'object ' + work } },
      { at: 0, work, event: 'source', detail: { source: 1, kind: 'peer', address: '10.0.0.7:47700' } },
      { at: 0, work, event: 'ready', detail: { name: 'object ' + work, root: 'root' + work, link: 'pudn://v1/x', size: 20, signed: null, held: [], files: [{ path: 'film.mp4', offset: 0, length: 20 }], blocks: [[10, 2]] } },
      { at: 0, work, event: 'state', detail: { info: { state: 'downloading', error: '', downloaded: true } } },
      { at: 1, work, event: 'connect', detail: { source: 1, others: 0, has: 2 } },
      { at: 2, work, event: 'ask', detail: { source: 1, index: 0, window: 4 } },
      { at: 8, work, event: 'answer', detail: { source: 1, index: 0, bytes: 10, checking: 0.1, result: 'kept' } }]) });
    window.pudnTools = { wanted: 'root2', read: async (since) => told(since), save: async (text) => { window.saved = text; }, pick: async () => window.saved ?? '', leave: () => { window.left = true; } };
  </script><iframe src="/extension/panel/index.html?in=app" width="900" height="600"></iframe>`;
  /* The page of the desktop app itself, with a program behind it that only answers */
  const told = `<script>
    const objects = [1, 2].map((n) => ({ id: 'i' + n, number: n, objectId: 'pudn:obj:v1:sha256-v1:root' + n, state: 'downloading', name: 'object ' + n, link: 'pudn://v1/x', error: '', signed: false, downloaded: true,
      totalBytes: 20, doneBytes: 10, blockCount: 2, doneBlocks: 1, fileCount: 1, peersActive: 1, downloadRate: 0, uploadRate: 0 }));
    const changes = ({ since }) => ({ changes: JSON.stringify({ epoch: 'e', at: 1, fresh: since === 0, more: false, removed: [], objects: since === 0 ? objects : [] }), problem: '' });
    const answers = { changes, files: () => [], poster: () => '', collect: () => ({ ids: [], problems: [], links: [] }), activity: ({ since }) => told(since) };
    window.heard = {};
    window.__pudu = { invoke: async (name, args) => answers[name]?.(args) ?? null, listen: (name, handler) => { heard[name] = handler; }, os: { writeClipboard: async () => {} }, window: { state: async () => ({}) } };
  </script>`;
  const [, engine] = /(const told = [^]*?)\n    window\.pudnTools/.exec(pages['/app.html']);
  const desktop = (name) => readFileSync(join(here, '../../../desktop/frontend', name));
  pages['/desktop/index.html'] = String(desktop('index.html')).replace('<head>', `<head><script>${engine}</script>${told}`);
  const read = (path) => {
    if (pages[path]) return Buffer.from(pages[path]);
    try {
      if (path.includes('..')) return null;
      if (path.startsWith('/desktop/')) return desktop(path.slice(9));
      if (path.startsWith('/extension/')) return readFileSync(join(here, '../..', path));
      return path.startsWith('/sdk/') ? readFileSync(join(sdk, 'js', path.slice(5))) : null;
    } catch {
      return null;
    }
  };
  const site = `http://127.0.0.1:${await listen(serveFiles(read))}`;
  return {
    folder, site, relay, link, film, listen, serveFiles, pages,
    async close() {
      for (const close of closing.reverse()) close();
      /* The browser's helpers may still write to the profile for a moment */
      for (let left = 20; left > 0; left--) {
        try {
          return rmSync(folder, { recursive: true, force: true });
        } catch {
          await new Promise((resolve) => setTimeout(resolve, 200));
        }
      }
    }
  };
}
