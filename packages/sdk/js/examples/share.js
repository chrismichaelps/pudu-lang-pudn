// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// node share.js <file-or-folder>
import { resolve } from 'node:path';
import { connect } from '../src/node.js';

const client = await connect();
const object = await client.share(resolve(process.argv[2]));
await object.done();
console.log(object.link);
client.close();
