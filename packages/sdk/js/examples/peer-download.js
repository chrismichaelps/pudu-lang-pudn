// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// node peer-download.js <pudn-link> [folder] - needs no PUDN session
import { mkdir, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { openLink } from '../src/peer/computer.js';

const object = await openLink(process.argv[2]);
for (const file of object.files) {
  const path = join(process.argv[3] ?? '.', ...(object.files.length > 1 ? [object.name] : []), file.path);
  await mkdir(dirname(path), { recursive: true });
  await writeFile(path, await file.stream());
  console.log(path);
}
object.close();
