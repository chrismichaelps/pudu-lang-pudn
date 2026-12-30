// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Whole messages over an encrypted session, and one answer to who is still there.

import { PudnError } from '../../content/problem.js';
import { fromUtf8, utf8 } from '../../format/encoding/text.js';
import { concat } from '../crypto/bytes.js';
import { MESSAGE } from '../wire/kinds.js';

const PIECE_BYTES = 1800;
const MESSAGE_BYTES = 64 * 1024;
const MOST_UNHEARD = 16;
const HEAR_MS = 20000;
const DECIDE_MS = 10 * 60 * 1000 + HEAR_MS;
const STILL_MS = 5000;

/** Why a conversation ended before anything was passed on. */
export class TalkEnd extends Error {
  constructor(kind, message = '') {
    super(message);
    this.kind = kind;
  }
}

function read(bytes) {
  const said = JSON.parse(fromUtf8(bytes));
  if (typeof said?.say !== 'string') throw new PudnError('the other end said something unreadable');
  return said;
}

/** One end of a conversation. */
export class Line {
  #channel;
  #heard = [];
  #wake = () => {};
  #end = new AbortController();

  constructor(channel) {
    this.#channel = channel;
    void this.#listen();
  }

  /** Aborted once the other end is gone. */
  get ended() { return this.#end.signal; }

  fingerprint(...of) { return this.#channel.fingerprint(...of); }

  async #listen() {
    try {
      for (;;) {
        const pieces = [];
        let size = 0;
        let more = true;
        while (more) {
          const { kind, body } = await this.#channel.receive();
          size += body.length;
          if (kind !== MESSAGE.DROP || body.length < 2 || body[0] > 1 || size > MESSAGE_BYTES) throw new PudnError('the other end broke the rules');
          more = body[0] === 1;
          pieces.push(body.subarray(1));
        }
        /* Nobody has this much to say before it is their turn */
        if (this.#heard.length === MOST_UNHEARD) throw new PudnError('the other end talks too much');
        this.#heard.push(read(concat(...pieces)));
        this.#wake();
      }
    } catch (error) {
      this.#heard = [];
      this.#end.abort(error);
      this.#wake();
      this.close();
    }
  }

  async say(what, facts = {}) {
    const bytes = utf8(JSON.stringify({ say: what, ...facts }));
    if (bytes.length > MESSAGE_BYTES) throw new PudnError('the message is too long');
    for (let at = 0; at < bytes.length; at += PIECE_BYTES) {
      const piece = bytes.subarray(at, at + PIECE_BYTES);
      await this.#channel.send(MESSAGE.DROP, concat(Uint8Array.of(at + piece.length < bytes.length ? 1 : 0), piece));
    }
  }

  /** The next message, whatever it is. */
  async hear() {
    const until = Date.now() + HEAR_MS;
    while (this.#heard.length === 0) {
      const left = until - Date.now();
      if (this.ended.aborted || left <= 0) throw new TalkEnd('broken', 'The line broke.');
      await new Promise((resolve) => {
        const timer = setTimeout(resolve, left);
        this.#wake = () => { clearTimeout(timer); resolve(); };
      });
    }
    return this.#heard.shift();
  }

  /** Wait for one word. Whoever still decides says so now and then. */
  async expect(word) {
    const until = Date.now() + DECIDE_MS;
    while (Date.now() < until) {
      const said = await this.hear();
      if (said.say === word) return said;
      if (said.say === 'no') throw new TalkEnd('declined', 'They said no.');
      if (said.say === 'refused') throw new TalkEnd('refused', String(said.why ?? ''));
      if (said.say !== 'wait') break;
    }
    throw new TalkEnd('broken', 'The line broke.');
  }

  /** Tell the other end that this takes a while, until `work` is done. */
  async during(work) {
    const pulse = setInterval(() => void this.say('wait').catch(() => {}), STILL_MS);
    let gone;
    const left = new Promise((_, reject) => {
      gone = () => reject(new TalkEnd('broken', 'They left.'));
      if (this.ended.aborted) gone();
      this.ended.addEventListener('abort', gone, { once: true });
    });
    try {
      return await Promise.race([work, left]);
    } finally {
      clearInterval(pulse);
      this.ended.removeEventListener('abort', gone);
    }
  }

  close() { this.#channel.close(); }
}
