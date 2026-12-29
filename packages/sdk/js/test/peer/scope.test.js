// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Strangers must not be able to send this program to places only it can reach.
import assert from 'node:assert/strict';
import dns from 'node:dns';
import http, { createServer } from 'node:http';
import { syncBuiltinESMExports } from 'node:module';
import os from 'node:os';
import { test } from 'node:test';
import { fetchPublic } from '../../src/peer/runtime/fetch.js';
import { isPublic, mayDial, scopeOf, SCOPE } from '../../src/peer/runtime/scope.js';

test('addresses are sorted by how far they reach', () => {
  const expected = {
    PUBLIC: ['8.8.8.8', '172.32.0.1', '2606:4700::1', '::ffff:8.8.8.8', '64:ff9b::8.8.8.8', '2002:808:808::1'],
    PRIVATE: ['10.1.2.3', '172.16.0.1', '192.168.1.1', '169.254.169.254', '100.64.0.1', 'fd00::1', 'fe80::1', '::ffff:10.0.0.1', '::ffff:a00:1'],
    MACHINE: ['127.0.0.1', '127.9.9.9', '::1', '::ffff:127.0.0.1', '::ffff:7f00:1', '0:0:0:0:0:ffff:7f00:0001'],
    NONE: ['0.0.0.0', '224.0.0.1', '255.255.255.255', '::', 'ff02::1', '64:ff9b::10.0.0.1', '64:ff9b::a9fe:a9fe', '64:ff9b::7f00:1', '2002:a00:1::', '2002:7f00:1::1', '::7f00:1', '64:ff9b:1::a00:1', '2001:0:1::1', 'fec0::1', 'localhost', 'example.com', '']
  };
  for (const [scope, hosts] of Object.entries(expected)) for (const host of hosts) assert.equal(scopeOf(host), SCOPE[scope], host);
});

test('a peer may only name places at least as open as its own', () => {
  assert.ok(mayDial('8.8.8.8', '1.1.1.1'));
  assert.ok(mayDial('10.0.0.9', '10.0.0.8') && mayDial('10.0.0.9', '1.1.1.1'));
  assert.ok(mayDial('127.0.0.1', '127.0.0.1') && mayDial('127.0.0.1', '10.0.0.8'));
  for (const host of ['127.0.0.1', '10.0.0.8', '169.254.169.254', '::1', '::ffff:7f00:1', 'router.local', '0.0.0.0', '239.1.1.1']) {
    assert.ok(!mayDial('8.8.8.8', host), host);
  }
  assert.ok(!mayDial('10.0.0.9', '127.0.0.1'));
  assert.ok(!mayDial(undefined, '1.1.1.1'));
  assert.ok(!mayDial('2002:7f00:1::1', '127.0.0.1') && !mayDial('64:ff9b::a00:1', '10.0.0.1'));
});

test('a public address of this computer is recognised in every form', (t) => {
  t.mock.method(os, 'networkInterfaces', () => ({ en0: [{ address: '198.51.100.7' }] }));
  syncBuiltinESMExports();
  for (const host of ['198.51.100.7', '::ffff:198.51.100.7', '64:ff9b::198.51.100.7', '2002:c633:6407::1']) {
    assert.ok(!mayDial('8.8.8.8', host) && !isPublic(host), host);
  }
  assert.ok(mayDial('8.8.8.8', '198.51.100.8') && mayDial('198.51.100.7', '198.51.100.7'));
  t.mock.restoreAll();
  syncBuiltinESMExports();
});

test('a name that turns private after a check still reaches nothing', async (t) => {
  let asked = 0;
  const server = createServer((_, reply) => { asked += 1; reply.end('secret'); });
  const port = await new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server.address().port)));
  t.after(() => server.close());
  for (const host of ['127.0.0.1', 'localhost', '[::ffff:127.0.0.1]', '2130706433', '0x7f.1']) {
    await assert.rejects(fetchPublic(`http://${host}:${port}/`), /private network/, host);
  }
  await dns.promises.lookup('localhost');
  assert.equal(asked, 0);
});

test('a server that breaks off or talks nonsense fails the read and nothing else', async (t) => {
  /* A public address cannot be served from here, so the connection is led to this machine underneath the check */
  const port = await new Promise((resolve) => {
    const server = createServer((request, reply) => {
      const chunk = '5\r\nhello\r\n';
      reply.socket.write('HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n' + chunk);
      setTimeout(() => (request.url === '/nonsense' ? reply.socket.write('zz\r\nnot a chunk\r\n') : reply.socket.destroy()), 30);
    });
    server.listen(0, '127.0.0.1', () => resolve(server.address().port));
    t.after(() => { server.closeAllConnections(); server.close(); });
  });
  const get = http.get;
  t.mock.method(http, 'get', (url, { agent, ...options }) => get(`http://127.0.0.1:${port}${url.pathname}`, options));
  for (const path of ['nonsense', 'cut']) {
    const reply = await fetchPublic(`http://8.8.8.8/${path}`);
    await assert.rejects(reply.arrayBuffer());
    const unread = await fetchPublic(`http://8.8.8.8/${path}`);
    await new Promise((resolve) => setTimeout(resolve, 100));
    assert.equal(unread.status, 200);
  }
  assert.ok(isPublic('8.8.8.8') && !isPublic('::1'));
});
