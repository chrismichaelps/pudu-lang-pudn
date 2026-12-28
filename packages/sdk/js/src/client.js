// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Client for a running PUDN session, over its local gateway.

const RETRY_MIN_MS = 250;
const RETRY_MAX_MS = 5000;
const FINISHED = new Set(['seeding', 'partial']);

/** A request the session refused, or a session that could not be reached. */
export class PudnError extends Error {
  constructor(message, { status = 0, code = 0, cause } = {}) {
    super(message, { cause });
    this.name = 'PudnError';
    this.status = status;
    this.code = code;
  }
}

class Emitter {
  #listeners = new Map();

  on(event, listener) {
    if (!this.#listeners.has(event)) this.#listeners.set(event, new Set());
    this.#listeners.get(event).add(listener);
    return this;
  }

  off(event, listener) {
    this.#listeners.get(event)?.delete(listener);
    return this;
  }

  once(event, listener) {
    const run = (...args) => {
      this.off(event, run);
      listener(...args);
    };
    return this.on(event, run);
  }

  emit(event, ...args) {
    for (const listener of [...(this.#listeners.get(event) ?? [])]) listener(...args);
  }
}

/** One file inside an object. */
export class PudnFile {
  constructor(object, info) {
    this.object = object;
    Object.assign(this, info);
    this.name = info.path.slice(info.path.lastIndexOf('/') + 1);
  }

  /** Fetch bytes `start` to `end`, both inclusive. Missing parts download first. */
  async #open({ start = 0, end = this.length - 1, signal } = {}) {
    if (!Number.isSafeInteger(start) || !Number.isSafeInteger(end) || start < 0) throw new RangeError('invalid range');
    if (this.length === 0 || start > end || start >= this.length) return new Response(new Uint8Array(0));
    const last = Math.min(end, this.length - 1);
    const reply = await fetch(this.streamUrl, { headers: { Range: `bytes=${start}-${last}` }, signal });
    if (!reply.ok) throw new PudnError(`could not read ${this.path}`, { status: reply.status });
    return reply;
  }

  /** Web ReadableStream of verified bytes. */
  async stream(range) {
    return (await this.#open(range)).body;
  }

  async arrayBuffer(range) {
    return (await this.#open(range)).arrayBuffer();
  }

  async text(range) {
    return new TextDecoder().decode(await this.arrayBuffer(range));
  }

  async blob(range) {
    return new Blob([await this.arrayBuffer(range)], { type: this.mimeType });
  }

  async *[Symbol.asyncIterator]() {
    const reader = (await this.stream()).getReader();
    try {
      for (let part = await reader.read(); !part.done; part = await reader.read()) yield part.value;
    } finally {
      await reader.cancel().catch(() => {});
    }
  }
}

/** One shared or downloading object. Properties refresh as the session reports changes. */
export class PudnObject extends Emitter {
  constructor(client, info) {
    super();
    this.client = client;
    this.info = info;
    this.removed = false;
  }

  get id() { return this.info.id; }
  get name() { return this.info.name; }
  get state() { return this.info.state; }
  get link() { return this.info.link; }
  get path() { return this.info.path; }
  get streamUrl() { return this.info.streamUrl; }
  get progress() { return this.info.totalBytes > 0 ? this.info.doneBytes / this.info.totalBytes : this.isDone ? 1 : 0; }
  get isReady() { return this.info.blockCount > 0; }
  get isDone() { return FINISHED.has(this.info.state); }

  /** Seconds left at the current speed, or Infinity. */
  get timeRemaining() {
    const left = this.info.totalBytes - this.info.doneBytes;
    return this.isDone ? 0 : this.info.downloadRate > 0 ? left / this.info.downloadRate : Infinity;
  }

  /** Called by the client with each new report. */
  update(info) {
    const before = this.info;
    const wasReady = this.isReady;
    const wasDone = this.isDone;
    this.info = info;
    this.emit('update', this);
    if (!wasReady && this.isReady) this.emit('metadata', this);
    if (before.doneBytes !== info.doneBytes) this.emit('progress', this);
    if (!wasDone && this.isDone) this.emit('done', this);
    if (before.state !== 'error' && info.state === 'error') this.emit('error', new PudnError(info.error));
  }

  #wait(met, signal) {
    return new Promise((resolve, reject) => {
      const settle = (finish, value) => {
        this.off('update', check).off('removed', gone);
        signal?.removeEventListener('abort', stop);
        finish(value);
      };
      const check = () => {
        if (met()) settle(resolve, this);
        else if (this.info.state === 'error') settle(reject, new PudnError(this.info.error));
      };
      const gone = () => settle(reject, new PudnError('the object was removed'));
      const stop = () => settle(reject, signal.reason);
      if (signal?.aborted) return reject(signal.reason);
      if (this.removed) return reject(new PudnError('the object was removed'));
      signal?.addEventListener('abort', stop);
      this.on('update', check).on('removed', gone);
      this.client.watch();
      check();
    });
  }

  /** Resolves once names, sizes, and files are known. */
  ready({ signal } = {}) { return this.#wait(() => this.isReady, signal); }

  /** Resolves once every selected file is here and verified. */
  done({ signal } = {}) { return this.#wait(() => this.isDone, signal); }

  async files() {
    const { files } = await this.client.request('GET', `/objects/${this.id}/files`);
    return files.map((f) => new PudnFile(this, f));
  }

  /** Exact descriptor bytes, as a `.pudn` file holds them. */
  descriptor() { return this.client.request('GET', `/objects/${this.id}/descriptor`, undefined, 'text'); }

  async #act(action, body = {}) {
    await this.client.request('POST', `/objects/${this.id}/${action}`, body);
    await this.refresh();
  }

  async refresh() {
    this.update(await this.client.request('GET', `/objects/${this.id}`));
    return this;
  }

  pause() { return this.#act('pause'); }
  resume() { return this.#act('resume'); }
  addPeer(address) { return this.#act('peers', { peer: address }); }

  /** Download only these files, given as PudnFile or index. No argument means all. */
  select(files = []) {
    return this.#act('select', { files: files.map((f) => (typeof f === 'number' ? f : f.index)) });
  }

  /** Forget the object. `deleteData` also deletes a finished download, never a shared original. */
  async remove({ deleteData = false } = {}) {
    await this.client.request('DELETE', `/objects/${this.id}${deleteData ? '?data=1' : ''}`);
    this.client.forget(this.id);
  }
}

/** A connection to one session. */
export class PudnClient extends Emitter {
  #base;
  #token;
  #objects = new Map();
  #watching = null;

  constructor({ url, token }) {
    super();
    this.#base = new URL('/v1', url).href;
    this.#token = token;
  }

  async request(method, path, body, as = 'json') {
    let reply;
    try {
      reply = await fetch(this.#base + path, {
        method,
        headers: { Authorization: `Bearer ${this.#token}` },
        body: body === undefined ? undefined : JSON.stringify(body)
      });
    } catch (cause) {
      throw new PudnError('the PUDN session is not reachable', { cause });
    }
    if (!reply.ok) {
      const problem = await reply.json().catch(() => ({}));
      throw new PudnError(problem.error ?? `the session answered ${reply.status}`, { status: reply.status, code: problem.code });
    }
    return as === 'text' ? reply.text() : reply.json();
  }

  status() { return this.request('GET', '/status'); }

  #adopt(info) {
    const held = this.#objects.get(info.id);
    if (held) {
      held.update(info);
      return held;
    }
    const object = new PudnObject(this, info);
    this.#objects.set(info.id, object);
    this.emit('add', object);
    return object;
  }

  forget(id) {
    const object = this.#objects.get(id);
    if (object) {
      this.#objects.delete(id);
      object.removed = true;
      object.emit('removed', object);
      this.emit('remove', object);
    }
  }

  async #add(source, { to, ...options } = {}) {
    return this.#adopt(await this.request('POST', '/objects', { ...source, ...options, downloadDir: to }));
  }

  /** Share a file or folder by absolute path. Options: name, sign, blockSize, paused. */
  share(path, options) { return this.#add({ path }, options); }

  /** Download from a link or descriptor text. Options: to (absolute folder), paused. */
  add(source, options) {
    return this.#add(source.startsWith('pudn:') ? { link: source } : { descriptor: source }, options);
  }

  async list() {
    const { objects } = await this.request('GET', '/objects');
    return this.#sync(objects);
  }

  async get(id) {
    return this.#adopt(await this.request('GET', `/objects/${encodeURIComponent(id)}`));
  }

  #sync(infos) {
    const live = new Set(infos.map((i) => i.id));
    for (const id of [...this.#objects.keys()]) if (!live.has(id)) this.forget(id);
    return infos.map((info) => this.#adopt(info));
  }

  /** Bytes per second for the whole session; 0 means no limit. */
  setLimits({ download = 0, upload = 0 } = {}) { return this.request('POST', '/limits', { download, upload }); }

  /** Stop the session itself, not just this connection. */
  shutdown() { return this.request('POST', '/shutdown', {}); }

  /** Start live updates. Waiting on an object does this by itself. */
  watch() {
    if (!this.#watching) {
      this.#watching = new AbortController();
      void this.#follow(this.#watching.signal);
    }
    return this;
  }

  /** Stop live updates so the program can exit. */
  close() {
    this.#watching?.abort();
    this.#watching = null;
  }

  async #follow(signal) {
    let delay = RETRY_MIN_MS;
    while (!signal.aborted) {
      try {
        const reply = await fetch(this.#base + '/events', { headers: { Authorization: `Bearer ${this.#token}` }, signal });
        if (!reply.ok) throw new PudnError('live updates were refused', { status: reply.status });
        delay = RETRY_MIN_MS;
        for await (const data of eventData(reply.body)) this.#sync(JSON.parse(data).objects);
        throw new PudnError('live updates ended');
      } catch (error) {
        if (signal.aborted) return;
        this.emit('disconnect', error);
      }
      await new Promise((resolve) => setTimeout(resolve, delay));
      delay = Math.min(delay * 2, RETRY_MAX_MS);
    }
  }
}

async function* eventData(body) {
  const reader = body.pipeThrough(new TextDecoderStream()).getReader();
  let held = '';
  for (let part = await reader.read(); !part.done; part = await reader.read()) {
    held += part.value;
    for (let cut = held.indexOf('\n\n'); cut !== -1; cut = held.indexOf('\n\n')) {
      const data = held.slice(0, cut).split('\n').filter((l) => l.startsWith('data: ')).map((l) => l.slice(6)).join('\n');
      held = held.slice(cut + 2);
      if (data) yield data;
    }
  }
}
