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
const TYPES = { js: 'text/javascript', html: 'text/html' };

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
    '/plain.html': '<!DOCTYPE html><title>Plain</title><p>Nothing here.',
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
  const read = (path) => {
    if (pages[path]) return Buffer.from(pages[path]);
    try {
      return path.startsWith('/sdk/') && !path.includes('..') ? readFileSync(join(sdk, 'js', path.slice(5))) : null;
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
