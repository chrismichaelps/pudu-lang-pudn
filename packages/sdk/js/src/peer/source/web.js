// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';
import { MAX_DESCRIPTOR_BYTES } from '../../format/limits.js';

/** Read a reply that must not be longer than expected. */
async function readUpTo(reply, limit) {
  const parts = [];
  let size = 0;
  const reader = reply.body.getReader();
  for (let part = await reader.read(); !part.done; part = await reader.read()) {
    size += part.value.length;
    if (size > limit) {
      await reader.cancel();
      throw new PudnError('the web server sent more than was asked for');
    }
    parts.push(part.value);
  }
  return new Uint8Array(await new Blob(parts).arrayBuffer());
}

/**
 * An ordinary web server that keeps the files. An address that ends in `/` is the folder of the
 * object's paths; any other is its only file. The descriptor is beside it, with `.pudn` added.
 */
export class WebSource {
  #address;
  #request;
  #files = [];
  #closing = new AbortController();

  constructor(address, request) {
    this.#address = address;
    this.#request = (url, options) => request(url, { ...options, signal: this.#closing.signal });
  }

  async descriptor() {
    const url = new URL(this.#address);
    url.pathname = `${url.pathname.replace(/\/$/, '')}.pudn`;
    const reply = await this.#request(url);
    if (!reply.ok) throw new PudnError('the web server has no descriptor', { status: reply.status });
    return readUpTo(reply, MAX_DESCRIPTOR_BYTES);
  }

  /** The web server is assumed to have everything the descriptor lists. */
  /** What is there is looked up file by file, so the descriptor comes first. */
  get mapsFiles() { return true; }

  async map({ files }) {
    this.#files = files;
    if (files.length > 1 && !this.#address.endsWith('/')) throw new PudnError('this web address holds one file only');
    return () => true;
  }

  async others() { return []; }

  #urlOf(file) {
    if (!this.#address.endsWith('/')) return this.#address;
    return new URL(file.path.split('/').map(encodeURIComponent).join('/'), this.#address).href;
  }

  async block({ offset, length }) {
    const out = new Uint8Array(length);
    const parts = this.#files.map(async (file) => {
      const from = Math.max(offset, file.offset);
      const to = Math.min(offset + length, file.offset + file.length);
      if (from >= to) return;
      const range = `bytes=${from - file.offset}-${to - file.offset - 1}`;
      const reply = await this.#request(this.#urlOf(file), { headers: { Range: range } });
      if (reply.status !== 206 && !(reply.status === 200 && to - from === file.length)) {
        await reply.body?.cancel();
        throw new PudnError('the web server does not send parts of files', { status: reply.status });
      }
      out.set(await readUpTo(reply, to - from), from - offset);
    });
    await Promise.all(parts);
    return out;
  }

  close() { this.#closing.abort(new PudnError('the connection was closed here')); }
}
