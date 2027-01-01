// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../content/emitter.js';
import { follow } from './feed.js';
import { Gateway } from './gateway.js';
import { createIntake, kindOfText } from './intake.js';
import { PudnObject } from './object.js';
import { Channels } from './channels.js';
import { Sending } from './sending.js';

/** A connection to one session. */
export class PudnClient extends Emitter {
  #gateway;
  #objects = new Map();
  #watching = null;

  constructor(options) {
    super();
    this.#gateway = new Gateway(options);
    /** Sending to people, and receiving from them. */
    this.sending = new Sending(this);
    /** Links that stay while what they lead to changes. */
    this.channels = new Channels(this);
  }

  request(method, path, body, as) { return this.#gateway.request(method, path, body, as); }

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

  async #add(kind, source, options) {
    return this.#adopt(await this.request('POST', '/objects', createIntake(kind, source, options)));
  }

  /** Share a file or folder by absolute path. Options: name, sign, blockSize, location, paused. */
  share(path, options) { return this.#add('path', path, options); }

  /** Download from a link or descriptor text. Options: to (absolute folder), paused. */
  add(source, options) { return this.#add(kindOfText(source), source, options); }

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

  /** How many downloads run at once, and how many seconds one may receive nothing while others wait. 0 means the usual. */
  setQueue({ most = 0, patience = 0 } = {}) { return this.request('POST', '/manage/queue', { most, patience }); }

  /** The goal of finished downloads that have none of their own. Ratio is a percent; 0 is no goal. */
  setUsualGoal({ ratio = 0, seconds = 0 } = {}) { return this.request('POST', '/manage/goal', { ratio, seconds }); }

  /** Stop the session itself, not just this connection. */
  shutdown() { return this.request('POST', '/shutdown', {}); }

  /** Start live updates. Waiting on an object does this by itself. */
  watch() {
    if (!this.#watching) {
      this.#watching = new AbortController();
      void follow(this.#gateway, this.#watching.signal, {
        readers: {
          objects: ({ objects }) => this.#sync(objects), drops: (board) => this.sending.update(board),
          channels: (all) => this.channels.update(all)
        },
        onDisconnect: (error) => this.emit('disconnect', error)
      });
    }
    return this;
  }

  /** Stop live updates so the program can exit. */
  close() {
    this.#watching?.abort();
    this.#watching = null;
  }
}
