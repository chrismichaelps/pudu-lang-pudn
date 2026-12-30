// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { ContentFile } from '../content/file.js';
import { Emitter } from '../content/emitter.js';
import { PudnError } from '../content/problem.js';
import { watched } from '../content/watch.js';
import { formatLink } from '../format/link/format.js';
import { parseLink } from '../format/link/parse.js';
import { MemoryStore } from './exchange/store.js';
import { Swarm } from './exchange/swarm.js';
import { createHolding } from './share/holding.js';
import { Host } from './share/host.js';

const READ_AHEAD_BYTES = 8 * 1024 * 1024;

/** One file of a remote object. Reading waits only for the blocks it needs. */
export class RemoteFile extends ContentFile {
  async open(start, end, signal) {
    return new Response(this.object.streamBytes(this.offset + start, this.offset + end + 1, signal), {
      headers: { 'Content-Type': this.mimeType, 'Content-Length': String(end - start + 1) }
    });
  }
}

async function offered(host) {
  try {
    await host.ready;
    return host;
  } catch (cause) {
    host.close();
    throw new PudnError('no relay could be reached', { cause });
  }
}

/** An object fetched by this program itself, with no session on the computer. */
export class RemoteObject extends Emitter {
  #swarm;
  #store;
  #host = null;
  #doneBytes = 0;

  constructor(link, swarm, store) {
    super();
    this.link = link;
    this.#swarm = swarm;
    this.#store = store;
    const { descriptor } = swarm;
    this.name = descriptor.name;
    this.totalBytes = descriptor.totalSize;
    this.publisherKey = descriptor.publisherKey;
    this.files = descriptor.files.map((file) => new RemoteFile(this, file));
    for (const block of descriptor.blocks) if (store.has(block.index)) this.#doneBytes += block.length;
    swarm.on('disconnect', (error) => this.emit('disconnect', error));
    swarm.on('block', (block) => {
      this.#doneBytes += block.length;
      this.emit('progress', this);
      if (this.isDone) this.emit('done', this);
    });
  }

  get doneBytes() { return this.#doneBytes; }
  get isDone() { return this.#store.size === this.#swarm.descriptor.blocks.length; }
  get progress() { return this.isDone ? 1 : this.#doneBytes / this.totalBytes; }
  get sources() { return this.#swarm.sources; }

  #blockAt(byte) {
    const { blocks } = this.#swarm.descriptor;
    let low = 0;
    let high = blocks.length - 1;
    while (low < high) {
      const middle = (low + high + 1) >> 1;
      if (blocks[middle].offset <= byte) low = middle;
      else high = middle - 1;
    }
    return low;
  }

  /** Verified bytes `start` up to but not including `end`, as they arrive. */
  streamBytes(start, end, signal) {
    const { blocks } = this.#swarm.descriptor;
    const swarm = this.#swarm;
    const last = this.#blockAt(end - 1);
    const reach = Math.max(1, Math.floor(READ_AHEAD_BYTES / Math.max(1, blocks[0].length)));
    let index = this.#blockAt(start);
    let forget = () => {};
    return new ReadableStream({
      async pull(controller) {
        forget();
        const ahead = Array.from({ length: Math.min(reach, last - index) }, (_, i) => index + 1 + i);
        const reading = swarm.read(index, signal);
        forget = swarm.expect(ahead);
        const { offset, length } = blocks[index];
        const bytes = await reading.catch((error) => {
          forget();
          throw error;
        });
        controller.enqueue(bytes.slice(Math.max(0, start - offset), Math.min(length, end - offset)));
        if (index++ === last) {
          forget();
          controller.close();
        }
      },
      cancel() { forget(); }
    }, { highWaterMark: 0 });
  }

  /** Get everything; resolves once each block is here and verified. */
  async download({ signal } = {}) {
    this.#swarm.wantAll();
    for (const { index } of this.#swarm.descriptor.blocks) await this.#swarm.read(index, signal);
    return this;
  }

  /** Give others at these relays the blocks that are here. Uses this computer's upload. */
  async share(relays = parseLink(this.link).relays) {
    if (relays.length === 0) throw new PudnError('sharing needs a relay');
    this.#host ??= new Host(await createHolding('download', {
      descriptor: this.#swarm.descriptor, bytes: this.#swarm.descriptorBytes, store: this.#store
    }), this.#swarm.runtime, relays, { report: this.#swarm.report, mirror: this.#swarm.mirror });
    return offered(this.#host);
  }

  close() {
    this.#host?.close();
    this.#swarm.close();
  }
}

/** Open a link once its descriptor is here and verified. */
export async function openRemote(runtime, link, { relays = [], store = new MemoryStore(), nearby, signal } = {}) {
  const parsed = parseLink(link);
  parsed.relays = [...new Set([...relays, ...parsed.relays])];
  const swarm = new Swarm(parsed, runtime, store, { nearby, report: watched('download', { link, root: parsed.merkleRoot, name: parsed.name }) });
  try {
    await new Promise((resolve, reject) => {
      const stop = () => reject(signal.reason);
      signal?.throwIfAborted();
      signal?.addEventListener('abort', stop, { once: true });
      swarm.once('ready', () => {
        signal?.removeEventListener('abort', stop);
        resolve();
      });
      swarm.start();
    });
  } catch (error) {
    swarm.close();
    throw error;
  }
  return new RemoteObject(link, swarm, store);
}

/** Share an object made by createDescriptor, from its files, at one relay or more. */
export async function hostCreated(runtime, created, relays) {
  if (!relays?.length) throw new PudnError('sharing needs a relay');
  const holding = await createHolding('files', created);
  const { name } = created.descriptor;
  const link = formatLink({ merkleRoot: holding.root, meta: holding.meta, name, relays: relays.filter((r) => !r.includes('/')) });
  const host = new Host(holding, runtime, relays, { link, name });
  host.link = link;
  return offered(host);
}
