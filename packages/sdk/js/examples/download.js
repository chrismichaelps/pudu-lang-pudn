// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// node download.js <pudn-link>
import { connect } from '../src/node.js';

const client = await connect();
const object = await client.add(process.argv[2]);
await object.ready();
for (const file of await object.files()) console.log(file.path, file.streamUrl);
object.on('progress', (o) => console.log(`${Math.round(o.progress * 100)}%  ${o.info.peersActive} peers`));
await object.done();
console.log(object.path);
client.close();
