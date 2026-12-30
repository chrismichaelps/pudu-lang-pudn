// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from '../../content/problem.js';
import { fromUtf8, utf8 } from '../../format/encoding/text.js';
import { MAX_DESCRIPTOR_BYTES } from '../../format/limits.js';
import { endpoint } from '../../format/link/endpoint.js';
import { concat } from '../crypto/bytes.js';
import { openChannel } from '../wire/channel.js';
import { CAPABILITY, MESSAGE } from '../wire/kinds.js';

const ANSWER_WAIT_MS = 30000;

/** Another peer, asked over one encrypted session. Answers come in the order of the questions. */
export class PeerSource {
  #channel;
  #link;
  #questions = [];
  #failure = null;
  #trusts;
  #mirror;

  constructor(channel, link, trusts, mirror = null) {
    this.#channel = channel;
    this.#link = link;
    this.#trusts = trusts;
    this.#mirror = mirror;
    void this.#listen();
  }

  /** `trusts` says for a host whether this peer may send us there. Behind a relay nobody knows where a peer is, so none is. */
  static async open(carrier, link, aead, trusts = null, mirror = null) {
    const source = new PeerSource(await openChannel(carrier, link.merkleRoot, aead), link, trusts, mirror);
    if (await mirror?.meet(source.#channel, true)) source.#fail(new PudnError('the relay led back here'));
    return source;
  }

  /** Whether this turned out to be a connection to ourselves. */
  async isSelf() { return await this.#mirror?.met(this.#channel, true) ?? false; }

  async #listen() {
    try {
      for (;;) {
        const { kind, body } = await this.#channel.receive();
        const question = this.#questions[0];
        if (!question || kind !== question.answer) throw new PudnError('the peer gave an answer nobody asked for');
        if (question.take(body)) this.#questions.shift().settle();
      }
    } catch (error) {
      this.#fail(error);
    }
  }

  #fail(error) {
    this.#failure ??= error;
    this.#channel.close();
    for (const question of this.#questions.splice(0)) question.refuse(this.#failure);
  }

  /** `take` sees each frame of the answer and says when it is whole. */
  #ask(kind, body, answer, take) {
    if (this.#failure) return Promise.reject(this.#failure);
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => this.#fail(new PudnError('the peer stopped answering')), ANSWER_WAIT_MS);
      let value;
      this.#questions.push({
        answer,
        take: (frame) => take(frame, (v) => { value = v; }),
        settle: () => { clearTimeout(timer); resolve(value); },
        refuse: (error) => { clearTimeout(timer); reject(error); }
      });
      this.#channel.send(kind, body).catch((error) => this.#fail(error));
    });
  }

  #once(kind, body, answer = kind) {
    return this.#ask(kind, body, answer, (frame, keep) => { keep(frame); return true; });
  }

  /** Peers that know block maps also accept root and descriptor digest together. */
  #objectKey() {
    const full = this.#channel.has(CAPABILITY.MAP) && this.#link.meta;
    return utf8(this.#link.merkleRoot + (full ? this.#link.meta : ''));
  }

  /** The descriptor's bytes, not checked yet. */
  async descriptor() {
    const parts = [];
    let size = 0;
    await this.#ask(MESSAGE.DESC, this.#objectKey(), MESSAGE.DESC, (frame) => {
      size += frame.length;
      if (size > MAX_DESCRIPTOR_BYTES + 65536 || (frame[0] === 1 && frame.length === 1)) throw new PudnError('the descriptor is too large');
      if (frame.length > 0) parts.push(frame.subarray(1));
      return frame[0] !== 1;
    });
    if (parts.length === 0) throw new PudnError('the peer does not have the descriptor');
    return concat(...parts);
  }

  /** Says for each block whether the peer has it. A peer without maps is assumed to have them all. */
  async map() {
    if (!this.#channel.has(CAPABILITY.MAP)) return () => true;
    const bits = await this.#once(MESSAGE.MAP, this.#objectKey());
    return (index) => (bits[index >> 3] >> (index & 7) & 1) === 1;
  }

  /** Addresses of other peers this one knows and may send us to. */
  async others() {
    if (!this.#trusts || !this.#channel.has(CAPABILITY.PEX)) return [];
    const list = fromUtf8(await this.#once(MESSAGE.PEX, this.#objectKey()));
    return list.split(',').map(endpoint).filter((at) => at && this.#trusts(at.slice(0, at.lastIndexOf(':')).replace(/^\[|\]$/g, '')));
  }

  /** One block, not checked yet; empty when the peer does not have it. */
  block({ digestHex }) { return this.#once(MESSAGE.GETB, utf8(digestHex), MESSAGE.BLOCK); }

  close() {
    this.#channel.send(MESSAGE.BYE).catch(() => {});
    this.#fail(new PudnError('the connection was closed here'));
  }
}
