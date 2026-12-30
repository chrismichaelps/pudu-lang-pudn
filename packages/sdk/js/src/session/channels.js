// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { allowanceOf } from '../content/allowance.js';
import { Emitter } from '../content/emitter.js';
import { PudnError } from '../content/problem.js';
import { locationOf } from './intake.js';

const keyOf = (channel) => (typeof channel === 'string' ? channel : channel.key);

/** What is made current: an object of the session, or a path that becomes one. */
function editionOf(edition, { location } = {}) {
  return typeof edition === 'string' ? { path: edition, location: locationOf(location) } : { object: edition.id };
}

/** `take` is a limit in bytes, true for any size, or false to only show what is new. */
function wantsOf({ take, to }) {
  if (take !== undefined && typeof take !== 'boolean' && typeof take !== 'number') throw new PudnError('take is a number of bytes, true for any size, or false');
  const allowed = take === true ? Infinity : allowanceOf(take === false ? 0 : take);
  return {
    get: take === undefined ? undefined : allowed > 0,
    mostBytes: allowed === 0 ? undefined : allowed === Infinity ? 0 : allowed,
    downloadDir: to
  };
}

/** Links that stay while what they lead to changes. Emits `change` with all channels while the client watches. */
export class Channels extends Emitter {
  #client;

  constructor(client) {
    super();
    this.#client = client;
    this.list = [];
  }

  /** Called by the client with each new report. */
  update({ channels }) {
    this.list = channels;
    this.emit('change', channels);
  }

  #ask(action, body) { return this.#client.request('POST', `/channels/${action}`, body); }

  /** Every channel, of our own and followed, as it is now. */
  async refresh() {
    this.update(await this.#client.request('GET', '/channels'));
    return this.list;
  }

  /** Make a channel of our own. Its link never changes. `secret` goes on with a key kept elsewhere. */
  async open(name, edition, { seconds, secret, ...options } = {}) {
    return this.#ask('open', { name, lifetime: seconds, secret, ...(edition ? editionOf(edition, options) : {}) });
  }

  /** Make something else current. */
  async publish(channel, edition, { name, seconds, ...options } = {}) {
    return this.#ask('publish', { channel: keyOf(channel), name, lifetime: seconds, ...editionOf(edition, options) });
  }

  /** Take back what is current. Whoever got it through the channel stops passing it on. */
  withdraw(channel) { return this.#ask('withdraw', { channel: keyOf(channel) }); }

  /** Close a channel for good, also when its key was stolen. */
  end(channel) { return this.#ask('end', { channel: keyOf(channel) }); }

  /** The key of a channel of our own. Whoever has it can publish there. */
  async secret(channel) { return (await this.#ask('secret', { channel: keyOf(channel) })).secret; }

  /** Take what is current on somebody's channel, now and later. */
  async follow(link, options = {}) { return this.#ask('follow', { link, ...wantsOf(options) }); }
  async change(channel, options) { return this.#ask('change', { channel: keyOf(channel), ...wantsOf(options) }); }

  /** Get the current one this once. */
  fetch(channel) { return this.#ask('fetch', { channel: keyOf(channel) }); }

  /** Look for news now. */
  check(channel) { return this.#ask('check', { channel: keyOf(channel) }); }

  /** One of our own that has not ended is refused, unless `loseKey` says that its key may go too. */
  forget(channel, { loseKey = false } = {}) { return this.#ask('forget', { channel: keyOf(channel), loseKey }); }
}
