// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { allowanceOf } from '../content/allowance.js';
import { Emitter } from '../content/emitter.js';
import { locationOf } from './intake.js';

/** What the session calls each choice that has another name here. */
function requestOf({ give = [], objects = [], location, seconds, takeUpTo, to, ...rest }) {
  const allowed = allowanceOf(takeUpTo);
  return {
    ...rest, paths: give, location: locationOf(location), objects: objects.map((one) => (typeof one === 'string' ? one : one.id)), lifetime: seconds, downloadDir: to,
    /* The session reads 0 as any size */
    ...(allowed > 0 ? { takeAll: true, mostBytes: allowed === Infinity ? 0 : allowed } : {})
  };
}

/** Sending from person to person through a session. Emits `change` with the whole board while the client watches. */
export class Sending extends Emitter {
  #client;

  constructor(client) {
    super();
    this.#client = client;
    this.board = { name: '', drops: [], contacts: [] };
  }

  /** Called by the client with each new report. */
  update(board) {
    this.board = board;
    this.emit('change', board);
  }

  #ask(action, body) { return this.#client.request('POST', `/drops/${action}`, body); }

  /** Drops, the people at them, and contacts, as they are now. */
  async refresh() {
    this.update(await this.#client.request('GET', '/drops'));
    return this.board;
  }

  /** Wait for somebody: with `give`, `objects` or `note` they receive, without they bring something. */
  async open(options = {}) {
    const { give, objects, note } = options;
    const gives = Boolean(give?.length || objects?.length || note);
    return this.#ask('open', { way: gives ? 'give' : 'take', ...requestOf(options) });
  }

  /** Go to somebody who waits, by their code or link. */
  async visit(invitation, options = {}) { return this.#ask('call', { ...requestOf(options), to: invitation }); }

  /** Open a circle of devices that see each other, or join the one of a code or link. */
  async circle(invitation, options = {}) {
    return this.#ask(invitation ? 'call' : 'open', { ...requestOf(options), way: 'meet', to: invitation });
  }

  /** Send to a device that is in a circle with this session. */
  async sendTo(device, options) {
    return this.#ask('call', { ...requestOf(options), device: typeof device === 'string' ? device : device.id });
  }

  /** Send to people met before. Each gets it once there, however long that takes within `seconds`. */
  async send(contacts, options) {
    const { drops } = await this.#ask('send', { ...requestOf(options), contacts: contacts.map((one) => (typeof one === 'string' ? one : one.id)) });
    return drops;
  }

  /** Say yes to a guest who is asking. `to` is a folder of its own for this one. */
  accept(guest, { to, remember = false } = {}) { return this.#ask('answer', { guest: guest.id, accept: true, remember, downloadDir: to }); }
  decline(guest) { return this.#ask('answer', { guest: guest.id, accept: false }); }
  close(drop) { return this.#ask('close', { drop: drop.id }); }

  /** The keeper removes one device. The circle gets a new link, and the old link admits nobody. */
  remove(drop, device) { return this.#ask('remove', { drop: drop.id, device: typeof device === 'string' ? device : device.id }); }

  /** Change the name of a contact, or whether it is trusted to send without asking. */
  change(contact, { name, trusted }) { return this.#ask('contact', { contact: contact.id, name, trusted }); }
  forget(contact) { return this.#ask('forget', { contact: contact.id }); }

  /** What others see when they meet this session, and what `device` it is on. */
  introduce(name, { device } = {}) { return this.#ask('name', { name, device }); }
}
