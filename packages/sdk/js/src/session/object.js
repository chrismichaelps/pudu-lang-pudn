// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../content/emitter.js';
import { PudnFile } from './file.js';
import { PudnError } from '../content/problem.js';
import { watched } from '../content/watch.js';
import { createState } from './state.js';

/** What a tool may see: not the addresses that open the files, nor where they lie on this computer. */
const shown = ({ streamUrl, path, ...info }) => info;

/** One shared or downloading object. Properties refresh as the session reports changes. */
export class PudnObject extends Emitter {
  #state;
  #report;

  constructor(client, info) {
    super();
    this.client = client;
    this.info = info;
    this.#state = createState(info.state);
    this.removed = false;
    this.#report = watched('session', { link: info.link, name: info.name });
    this.on('removed', () => this.#report?.('close'));
    this.#report?.('state', { info: shown(info) });
  }

  get id() { return this.info.id; }
  get name() { return this.info.name; }
  get state() { return this.info.state; }
  get link() { return this.info.link; }
  get path() { return this.info.path; }
  get streamUrl() { return this.info.streamUrl; }
  get progress() { return this.info.totalBytes > 0 ? this.info.doneBytes / this.info.totalBytes : this.isDone ? 1 : 0; }
  get isReady() { return this.info.blockCount > 0; }
  get isDone() { return this.#state.isDone; }

  /** Seconds left at the current speed, or Infinity. */
  get timeRemaining() {
    const left = this.info.totalBytes - this.info.doneBytes;
    return this.isDone ? 0 : this.info.downloadRate > 0 ? left / this.info.downloadRate : Infinity;
  }

  /** Called by the client with each new report. */
  update(info) {
    const before = this.info;
    const wasReady = this.isReady;
    const was = this.#state;
    this.info = info;
    this.#report?.('state', { info: shown(info) });
    this.#state = createState(info.state);
    this.emit('update', this);
    if (!wasReady && this.isReady) this.emit('metadata', this);
    if (before.doneBytes !== info.doneBytes) this.emit('progress', this);
    if (!was.isDone && this.isDone) this.emit('done', this);
    if (!was.isFailed && this.#state.isFailed) this.emit('error', new PudnError(info.error));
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
        else if (this.#state.isFailed) settle(reject, new PudnError(this.info.error));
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

  async #manage(action, body = {}) {
    const info = await this.client.request('POST', `/manage/${action}`, { object: this.id, ...body });
    if (info?.id) this.update(info);
    else await this.refresh();
  }

  /** Bytes per second for this object; 0 means no limit of its own. */
  limit({ download = 0, upload = 0 } = {}) { return this.#manage('limits', { download, upload }); }

  /** Share a finished download until this ratio, in percent, or this many seconds. 0 is no goal. */
  goal({ ratio = 0, seconds = 0 } = {}) { return this.#manage('goal', { ratio, seconds }); }

  /** Follow the goal of the session again. */
  usualGoal() { return this.#manage('goal', { usual: true }); }

  /** How much files are wanted: skip, low, normal, or high. No files means all of them. */
  rank(priority, files) {
    const body = { priority };
    if (files) body.files = files.map((f) => (typeof f === 'number' ? f : f.index));
    return this.#manage('rank', body);
  }

  /** Where this download goes among those that wait: first, earlier, later, or last. */
  turn(to) { return this.#manage('turn', { to }); }

  /** Start this download even if others are waiting. */
  hurry() { return this.#manage('hurry'); }

  /** Read the files again and fetch what is damaged or missing. */
  check() { return this.#manage('check'); }

  /** Move a finished or partial download to an absolute folder. */
  moveTo(folder) { return this.#manage('move', { folder }); }

  /** A short name shown with the object. An empty name takes the label away. */
  label(text) { return this.#manage('label', { label: text }); }

  /** The folder, the block map, and the sources of this object. */
  details() { return this.client.request('GET', `/objects/${this.id}/details`); }

  /** Name a web address that keeps the same files, here and in the link. */
  addSource(address) { return this.#act('sources', { web: address }); }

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
