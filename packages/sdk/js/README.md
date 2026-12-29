# @chrismichaelps/pudn

Share, download, and verify PUDN objects from JavaScript. ESM, Node 20 or later, no dependencies. It talks to a local PUDN session, which the `pudn` command starts when needed (see [`../README.md`](../README.md)).

The package is not on the public npm registry yet. Install it from a checkout of this repository:

```bash
npm install ./packages/sdk/js
```

Entry points:

- `@chrismichaelps/pudn`: `PudnClient`, `PudnObject`, `PudnFile`, `PudnError`, and the format helpers. It does not include `connect()`.
- `@chrismichaelps/pudn/node`: everything above, plus `connect()`, which finds or starts the local session.
- `@chrismichaelps/pudn/format`: descriptor and link helpers that run anywhere.

## Connect

```js
import { connect } from '@chrismichaelps/pudn/node';

const client = await connect({
  home: undefined,   // state folder; PUDN_HOME or ~/.pudn by default
  start: true,       // start a session when none is running (default)
  command: 'pudn',   // the command used to start it
});
```

`client.status()` returns the session name, version, pid, ports, and object count. `client.close()` ends the connection; it does not stop the session. `client.shutdown()` stops the session.

## Share

```js
const object = await client.share('/abs/path/file.mp4', { name: 'Movie.mp4', sign: false, blockSize: 0, paused: false });
await object.done();
console.log(object.link);   // pudn://v1/...
```

`blockSize` 0 lets the session pick the block size. `sign: true` signs the descriptor with this session's publisher key.

## Add

```js
const object = await client.add('pudn://v1/...', { to: '/abs/downloads', paused: false });
await object.ready();   // descriptor known, files listed
for (const file of await object.files()) {
  console.log(file.path, file.streamUrl);   // streamUrl works in a media player
}
await object.done();
console.log(object.path);
```

`client.add()` accepts a `pudn://` link or the text of a `.pudn` file. `client.list()` and `client.get(id)` return the objects in the session.

## Files and progress

```js
await object.select([0, 2]);            // empty or omitted means all files
object.on('progress', (o) => {
  console.log(`${Math.round(o.progress * 100)}%  ${o.info.peersActive} peers`);
});
object.on('done', (o) => console.log('done', o.path));
object.on('error', (err) => console.error(err.message));

const [file] = await object.files();
const bytes = await file.arrayBuffer({ start: 0, end: 1023 });   // inclusive byte range
const stream = await file.stream({ start: 4096 });
```

`object.progress` runs from 0 to 1. `object.pause()`, `object.resume()`, `object.addPeer('host:port')`, and `object.remove({ deleteData })` change the object. `object.refresh()` reloads its report. Events: `update`, `metadata`, `progress`, `done`, `error`, `removed` on an object; `add`, `remove`, `disconnect` on the client.

## Format helpers

```js
import { createDescriptor, parseDescriptor, parseLink, formatLink } from '@chrismichaelps/pudn/format';

const { descriptor, text, link, sources } = await createDescriptor(files, { name: 'Album' });
// text: the exact bytes to save as a .pudn file; link: the pudn:// link

const parsed = parseLink('pudn://v1/...?root=...&meta=...&peer=192.168.1.5:47700');
// { objectId, merkleRoot, meta, name, peers, relays }

const desc = await parseDescriptor(text, { merkleRoot: parsed.merkleRoot, meta: parsed.meta });

formatLink({ merkleRoot, meta, name, peers: ['[::1]:7001'], relays: ['relay.example:47790'] });
```

`createDescriptor` takes `File` objects or `{ path, blob }` items. `options.name` is required when there is more than one file; a single file uses its own name by default. It returns the descriptor, its text, the link, and the byte sources.

## Errors

- `PudnFormatError` (from `format`): a malformed link, descriptor, or option.
- `PudnError` (from the root entry point and `node`): a failed call to the session. It has `status` (HTTP status, 0 when the session was not reached) and `code`.

## Limits

- Links carry peers and relays only as hints. Every block is hash-checked, so a wrong peer cannot feed bad data.
- A link can list up to 8 peers and 4 relays. Malformed entries are ignored.
- A relay given as a host name on port 443 is reached through TLS 1.2 or newer carrying a WebSocket, as browser pages reach it. Other addresses are reached over plain connections.
- `connect()` reaches only a session on this machine.
- A descriptor holds at most 512 files and 65536 blocks.
- There is no global peer lookup, router port mapping, or hole punching. See [`../README.md`](../README.md#limits).

See [`examples/share.js`](examples/share.js) and [`examples/download.js`](examples/download.js).
