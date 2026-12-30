// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A page in a real browser, with an ordinary session on the other side of a relay.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createServer as createTcpServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, extname, join, normalize } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { connect } from '../../src/node.js';
import { formatLink, parseLink } from '../../src/format/index.js';

const browser = [
  process.env.PUDN_BROWSER, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/usr/bin/google-chrome', '/usr/bin/chromium'
].find((path) => path && existsSync(path));
/* A translated Node would otherwise start the translated half of the browser */
const launcher = process.platform === 'darwin' ? ['/usr/bin/arch', '-arm64', '-x86_64', browser] : [browser];
const folder = join(dirname(fileURLToPath(import.meta.url)), '../..');
const command = join(folder, '../native/pudn_sdk/pudn');
const TYPES = { '.js': 'text/javascript', '.html': 'text/html' };

const PAGE = `<!doctype html><script type="module">
import { openLink, shareObject } from '/src/peer/index.js';
import { createDescriptor } from '/src/format/index.js';
const tell = (what) => fetch('/told', { method: 'POST', body: JSON.stringify(what) });
const hex = async (buffer) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', buffer))].map((b) => b.toString(16).padStart(2, '0')).join('');
try {
  const { link, relay } = await (await fetch('/task')).json();
  const from = performance.now();
  const object = await openLink(link);
  const digest = await hex(await object.files[0].arrayBuffer());
  const took = performance.now() - from;
  object.close();
  const bytes = crypto.getRandomValues(new Uint8Array(60000));
  const host = await shareObject(await createDescriptor([{ path: 'made in a page.bin', blob: new Blob([bytes]) }]), { relays: [relay] });
  await tell({ digest, took, link: host.link, shared: await hex(bytes) });
} catch (error) {
  await tell({ error: String(error?.stack ?? error) });
}
</script>`;

const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

/** Helpers of the browser write to its profile for a moment after it is gone. */
async function clear(work, tries = 50) {
  try {
    rmSync(work, { recursive: true, force: true });
  } catch (error) {
    if (tries === 0) throw error;
    await new Promise((resolve) => setTimeout(resolve, 200));
    await clear(work, tries - 1);
  }
}

const listen = (server) => new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server.address().port)));

test('a page downloads from a session, and a session from a page', { skip: !browser, timeout: 90_000 }, async (t) => {
  const work = mkdtempSync(join(tmpdir(), 'pudn-browser-'));
  const probe = createTcpServer();
  const relayPort = await listen(probe);
  await new Promise((resolve) => probe.close(resolve));
  const relay = `127.0.0.1:${relayPort}`;
  const environment = { ...process.env, PUDN_LOCAL_ONLY: '1', PUDN_NO_DISCOVERY: '1', PUDN_RELAY: relay };
  Object.assign(process.env, environment);
  const relaying = spawn(command, ['relay', '--port', String(relayPort), '--no-discovery'], { env: environment });
  t.after(() => relaying.kill());
  await new Promise((resolve) => relaying.stdout.once('data', resolve));

  const session = await connect({ home: join(work, 'home'), command });
  t.after(async () => { await session.shutdown().catch(() => {}); session.close(); });
  const movie = randomBytes(20_000_000);
  writeFileSync(join(work, 'movie.bin'), movie);
  const shared = await (await session.share(join(work, 'movie.bin'), { blockSize: 262144 })).done();
  const link = formatLink({ ...parseLink(shared.link), peers: [], relays: [relay] });

  let told;
  const answer = new Promise((resolve) => { told = resolve; });
  const server = createServer(async (request, reply) => {
    const { pathname } = new URL(request.url, 'http://x');
    if (pathname === '/told') {
      let text = '';
      for await (const part of request) text += part;
      reply.end();
      return told(JSON.parse(text));
    }
    if (pathname === '/task') return reply.end(JSON.stringify({ link, relay }));
    const type = TYPES[extname(pathname)] ?? 'text/html';
    const path = join(folder, normalize(pathname));
    if (pathname !== '/' && !(pathname.startsWith('/src/') && existsSync(path))) return reply.writeHead(404).end();
    return reply.writeHead(200, { 'Content-Type': type }).end(pathname === '/' ? PAGE : readFileSync(path));
  });
  const port = await listen(server);
  t.after(() => { server.closeAllConnections(); server.close(); });

  const running = spawn(launcher[0], [...launcher.slice(1), '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-gpu',
    ...(process.env.CI ? ['--no-sandbox'] : []), `--user-data-dir=${join(work, 'profile')}`, `http://127.0.0.1:${port}/`], { stdio: 'ignore' });
  t.after(() => new Promise((resolve) => { running.once('exit', resolve); running.kill(); }));
  /* Last, because these run in the order in which they are named */
  t.after(() => clear(work));

  const page = await answer;
  assert.equal(page.error, undefined);
  assert.equal(page.digest, sha(movie));
  t.diagnostic(`20 MB through a relay into a page in ${Math.round(page.took)} ms`);
  const object = await session.add(page.link, { to: join(work, 'got') });
  await object.done({ signal: AbortSignal.timeout(30_000) });
  assert.equal(sha(readFileSync(object.path)), page.shared);
});
