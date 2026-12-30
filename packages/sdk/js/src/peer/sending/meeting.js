// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { allowanceOf } from '../../content/allowance.js';
import { Emitter } from '../../content/emitter.js';
import { PudnError } from '../../content/problem.js';
import { createCode, showCode } from '../../format/invite/code.js';
import { formatInvite, parseInvite } from '../../format/invite/link.js';
import { placeOf } from '../../format/invite/root.js';
import { hostCreated, openRemote } from '../object.js';
import { Gifts } from './gifts.js';
import { greetCaller, greetHost } from './greeting.js';
import { Guest } from './guest.js';
import { TalkEnd } from './line.js';
import { Place } from './place.js';
import { createWay } from './ways.js';

const ONE_HOUR_S = 3600;
const MAX_GUESTS = 16;
const BUSY = 'Somebody else is there right now.';
const GUEST_ENDS = { declined: 'declined', refused: 'failed', broken: 'failed' };

/**
 * A meeting with somebody, wherever they are. Emits `guest` for each person who is there, and
 * `end` once nobody else can come. What was passed on keeps moving until `close`.
 */
export class Meeting extends Emitter {
  #runtime;
  #way;
  #terms;
  #gifts;
  #door = new AbortController();
  #work = new AbortController();
  #place;
  #live = 0;
  #expires = null;

  constructor(runtime, { give = [], note = '', name = '', relays = [], uses = 1, seconds = ONE_HOUR_S, confirm = false, takeUpTo = null }) {
    super();
    this.#runtime = runtime;
    this.#place = new Place(runtime);
    this.#way = give.length > 0 || note ? 'give' : 'take';
    this.#terms = { note, name, relays, uses: uses === 0 ? Infinity : uses, confirm, takeUpTo: allowanceOf(takeUpTo) };
    this.#gifts = new Gifts(give, relays, (created, at) => hostCreated(runtime, created, at));
    this.state = 'waiting';
    this.guests = [];
    if (seconds > 0) this.#expires = setTimeout(() => this.#finish('expired'), Math.min(seconds * 1000, 2 ** 31 - 1));
    this.#expires?.unref?.();
  }

  #finish(state) {
    if (this.#door.signal.aborted) return;
    clearTimeout(this.#expires);
    this.state = state;
    this.#door.abort();
    this.emit('end', state);
  }

  /** The whole conversation with one person, once the line stands. */
  async #talk(line, greet) {
    const guest = new Guest();
    const way = createWay(this.#way);
    this.guests.unshift(guest);
    this.guests.splice(MAX_GUESTS);
    this.#live += 1;
    let passed = false;
    try {
      guest.update(await greet());
      this.emit('guest', guest);
      const follow = await way.talk(line, guest, {
        ...this.#terms, gifts: this.#gifts, signal: this.#work.signal, open: (link, options) => openRemote(this.#runtime, link, options)
      });
      passed = true;
      this.#live -= 1;
      if ((this.#terms.uses -= 1) === 0) this.#finish('done');
      await follow();
    } catch (error) {
      const wasMoving = guest.objects.length === 0 && passed && this.#way === 'give' && error instanceof TalkEnd;
      if (wasMoving) guest.update({ state: 'passed' });
      else guest.update({ state: GUEST_ENDS[error.kind] ?? 'failed', error: error.message });
      if (error.kind === 'refused' && this.#way === 'give' && !passed) await line.say('refused', { why: error.message }).catch(() => {});
      return passed ? 'passed' : error.kind ?? 'broken';
    } finally {
      if (!passed) this.#live -= 1;
    }
    return 'passed';
  }

  async #receive(line) {
    const hello = await line.hear();
    if (hello.say !== 'hello') return;
    if (this.#door.signal.aborted) return line.say('refused', { why: 'Nobody waits here any more.' });
    if (hello.way !== createWay(this.#way).other) {
      return line.say('refused', { why: this.#way === 'give' ? 'They have something to give and take nothing here.' : 'They wait to be given something.' });
    }
    if (this.#live >= Math.min(MAX_GUESTS, this.#terms.uses)) return line.say('busy', { why: BUSY });
    await this.#talk(line, () => greetCaller(line, hello, this.#terms));
  }

  /** Wait at a new place, at every relay, until enough people came. */
  async host({ staysOpen, page }) {
    const { relays, name } = this.#terms;
    const code = createCode({ staysOpen });
    const root = await placeOf(code);
    this.code = showCode(code);
    this.link = formatInvite({ code, name, relays: relays.filter((relay) => !relay.includes('/')) }, { page });
    try {
      await this.#place.wait(relays, root, this.#door.signal, (line) => this.#receive(line));
    } catch (error) {
      this.close();
      throw error;
    }
    return this;
  }

  /** Go to the place of somebody else, again and again until they are there. */
  async visit(text) {
    const invite = parseInvite(text);
    const { relays } = this.#terms;
    for (const relay of invite.relays) if (!relays.includes(relay)) relays.push(relay);
    const ways = this.#place.waysTo({ peers: invite.peers, relays });
    this.state = 'calling';
    void this.#place.visit(ways, await placeOf(invite.code), this.#door.signal, (line) => this.#call(line));
    return this;
  }

  async #call(line) {
    const end = await this.#talk(line, () => greetHost(line, this.#way, this.#terms));
    if (end === 'declined') this.#finish('declined');
    if (end === 'refused') this.#finish('failed');
  }

  /** End everything, also what is still moving. */
  close() {
    this.#finish('closed');
    this.#work.abort(new PudnError('the meeting was closed'));
    this.#place.close();
    for (const { objects } of this.guests) for (const object of objects) object.close();
    this.#gifts.close();
  }
}

/** Wait for somebody. With `give` or `note` they receive, without they bring something. */
export async function openPlace(runtime, options = {}) {
  const { uses = 1, seconds = ONE_HOUR_S, page } = options;
  return new Meeting(runtime, { ...options, relays: [...(options.relays ?? [])] }).host({ page, staysOpen: uses !== 1 || seconds === 0 || seconds > ONE_HOUR_S });
}

/** Go to somebody who waits, by their code or link. */
export async function visitPlace(runtime, invitation, options = {}) {
  const meeting = new Meeting(runtime, { ...options, uses: 1, relays: [...(options.relays ?? [])] });
  try {
    return await meeting.visit(invitation);
  } catch (error) {
    meeting.close();
    throw error;
  }
}
