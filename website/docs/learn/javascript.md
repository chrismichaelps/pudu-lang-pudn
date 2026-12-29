---
title: "JavaScript"
description: "Use the @chrismichaelps/pudn package from Node to share, add, read, and manage objects through a local session."
level: "intermediate"
---

# JavaScript

The `@chrismichaelps/pudn` package talks to a local PUDN session from JavaScript. It uses ESM, requires Node 20 or later, and has no dependencies. It reaches only a session on the same machine, and it is not yet on the public npm registry, so it is installed from a checkout of the repository.

```bash
npm install ./packages/sdk/js
```

The root entry point exports `PudnClient`, `PudnObject`, `PudnFile`, `PudnError`, and the format helpers, but it does not include `connect()`. The `/node` entry point adds `connect()`, which finds a running session or starts one. The `/format` entry point holds the descriptor and link helpers and runs in any environment.

A client is obtained with `connect()`. The `home` option names the state folder, which defaults to `PUDN_HOME` or `~/.pudn`. The `start` option lets the function start a session when none is running, and `command` names the program used to start one. The `client.status()` call returns the session name, version, process id, ports, and object count. The `client.close()` call ends the connection without stopping the session, while `client.shutdown()` stops the session itself.

```js
import { connect } from '@chrismichaelps/pudn/node';

const client = await connect();
const object = await client.share('/abs/path/file.mp4');
await object.done();
console.log(object.link);   // pudn://v1/...
client.close();
```

The `share` call takes an absolute path and an options object with `name`, `sign`, `blockSize`, and `paused`. A `blockSize` of 0 lets the session pick the block size, and `sign: true` signs the descriptor with the session's publisher key. The `add` call accepts a link or the text of a `.pudn` file, together with a destination folder in `to`.

```js
const object = await client.add('pudn://v1/...', { to: '/abs/downloads', paused: false });
await object.ready();   // descriptor known, files listed
for (const file of await object.files()) {
  console.log(file.path, file.streamUrl);   // streamUrl works in a media player
}
await object.done();
console.log(object.path);
```

An object exposes `select`, which takes an array of file indexes and selects every file when the array is empty or omitted. Progress is reported through events, and the `progress` value of an object runs from 0 to 1. The object methods `pause`, `resume`, `addPeer`, and `remove` correspond to the command-line commands and the Pudu calls described in [Control transfers](control-transfers.md). File bytes are read with `arrayBuffer` for an inclusive byte range, and `stream` returns a stream from a given start offset.

```js
await object.select([0, 2]);
object.on('progress', (o) => {
  console.log(`${Math.round(o.progress * 100)}%  ${o.info.peersActive} peers`);
});
object.on('done', (o) => console.log('done', o.path));
object.on('error', (err) => console.error(err.message));

const [file] = await object.files();
const bytes = await file.arrayBuffer({ start: 0, end: 1023 });
const stream = await file.stream({ start: 4096 });
```

The format helpers work without a session. `createDescriptor` builds a descriptor, its exact text, and its link from files, and `parseLink` and `parseDescriptor` check the parts of an existing link. The helper `formatLink` writes a link from its parts.

```js
import { createDescriptor, parseDescriptor, parseLink, formatLink } from '@chrismichaelps/pudn/format';

const { descriptor, text, link, sources } = await createDescriptor(files, { name: 'Album' });
const parsed = parseLink('pudn://v1/...?root=...&meta=...&peer=192.168.1.5:47700');
const desc = await parseDescriptor(text, { merkleRoot: parsed.merkleRoot, meta: parsed.meta });
formatLink({ merkleRoot, meta, name, peers: ['[::1]:7001'], relays: ['relay.example:47790'] });
```

Two error classes are exported. `PudnFormatError` reports a malformed link, descriptor, or option. `PudnError` reports a failed call to the session and carries `status`, the HTTP status, which is 0 when the session was not reached, and `code`. A link may list up to 8 peers and 4 relays, a descriptor may hold at most 512 files and 65536 blocks, and the package has no global peer lookup, router port mapping, or hole punching.

## Peers without a session

The entry point `@chrismichaelps/pudn/peer` works without a session. The function `openLink(link, { relays, store, nearby, signal })` returns a remote object with the files, the methods `download()` and `share(relays)`, the `progress` value, and `close()`. Each file offers `arrayBuffer`, `stream`, `blob`, and `text`. The function `shareObject(created, { relays })` offers an object made with `createDescriptor`, and it resolves once a relay lists the object. In a browser page the entry point reaches relays and web addresses only. In Node it also dials direct peers, and it dials a web address only when that address is public, unless `nearby` is set. It ignores addresses told by a peer that lie in a narrower network than that peer, or that arrive through a relay. Both keep blocks in memory by default. A page must run in a secure context, either https or localhost, and an https page needs a relay reached over `wss`. On Linux a relay answers TLS on its own port, as [Run a relay](run-a-relay.md) describes. Elsewhere TLS must end at a proxy in front of the relay. A web server used by a page must allow cross-origin requests with the `Range` header. The examples are in `packages/sdk/js/examples`. The `format`, `content`, `session`, and `peer` parts of the package are folders in `src`.
