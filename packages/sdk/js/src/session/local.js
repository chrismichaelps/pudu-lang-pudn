// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Finds this user's PUDN session on this computer, starting it when needed.

import { execFile } from 'node:child_process';
import { readFile } from 'node:fs/promises';
import { homedir } from 'node:os';
import { join } from 'node:path';
import { promisify } from 'node:util';
import { PudnClient } from './client.js';
import { PudnError } from '../content/problem.js';

async function locate(home) {
  try {
    const token = (await readFile(join(home, 'token'), 'utf8')).trim();
    const { port } = JSON.parse(await readFile(join(home, 'daemon.json'), 'utf8'));
    const client = new PudnClient({ url: `http://127.0.0.1:${port}`, token });
    await client.status();
    return client;
  } catch {
    return null;
  }
}

/** Connect to the session under `home`. Set `start: false` to only use a running one. */
export async function connect({ home = process.env.PUDN_HOME ?? join(homedir(), '.pudn'), start = true, command = 'pudn' } = {}) {
  let client = await locate(home);
  if (!client && start) {
    try {
      await promisify(execFile)(command, ['list'], { env: { ...process.env, PUDN_HOME: home } });
    } catch (cause) {
      throw new PudnError(`could not start a session with "${command}"`, { cause });
    }
    client = await locate(home);
  }
  if (!client) throw new PudnError('no PUDN session is running');
  return client;
}
