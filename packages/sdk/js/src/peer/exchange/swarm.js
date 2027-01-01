// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Emitter } from '../../content/emitter.js';
import { PudnError } from '../../content/problem.js';
import { sha256Hex } from '../../format/encoding/digest.js';
import { parseDescriptor } from '../../format/descriptor/parse.js';
import { createSource, sourcesOf } from '../source/index.js';
import { Mirror } from './mirror.js';
import { Patience } from './patience.js';
import { gave, leave, newRank, next, PLACES, seat, stay, swap } from './rank.js';
import { Schedule } from './schedule.js';
import { Window } from './window.js';

const MAX_SOURCES = PLACES;
const MAX_KNOWN = 64;
const FULL_MS = 1000;
const IDLE_MS = 10000;
const LOOK_AGAIN_MS = 3000;
const LOOK_SOON_MS = 100;
const RANK_EVERY_MS = 1000;

const pause = (ms, signal) => new Promise((resolve) => {
  const timer = setTimeout(done, ms);
  function done() {
    clearTimeout(timer);
    signal.removeEventListener('abort', done);
    resolve();
  }
  signal.addEventListener('abort', done);
});

/** A block that does not match its digest. Its source is not asked again. */
class ForgedBlock extends PudnError {}

/** Gets one object's descriptor and blocks from every source at once, and checks each byte. */
export class Swarm extends Emitter {
  #link;
  #runtime;
  #nearby;
  #store;
  #known = new Map();
  #active = new Set();
  #closing = new AbortController();
  #schedule = null;
  #wakers = new Set();
  #report;
  #mirror = new Mirror();
  #rankedAt = 0;

  constructor(link, runtime, store, { nearby = false, report = null } = {}) {
    super();
    this.#report = report;
    this.#nearby = nearby;
    this.#link = link;
    this.#runtime = runtime;
    this.#store = store;
    this.descriptor = null;
    this.descriptorBytes = null;
  }

  get runtime() { return this.#runtime; }
  get report() { return this.#report; }
  get mirror() { return this.#mirror; }
  get sources() { return this.#active.size; }

  start() {
    for (const { kind, address } of sourcesOf(this.#link, this.#runtime)) this.#learn(kind, address);
    if (this.#known.size === 0) throw new PudnError('the link names no peer, relay or web address this program can reach');
  }

  #learn(kind, address) {
    const key = `${kind} ${address}`;
    if (this.#known.has(key) || this.#known.size >= MAX_KNOWN) return;
    const source = this.#known.size + 1;
    this.#known.set(key, { kind, address, rank: newRank(), failed: false, waits: true, wake: null });
    this.#report?.('source', { source, kind, address });
    void this.#keep(kind, address, source);
    this.#fill();
  }

  #entries() { return [...this.#known.values()]; }

  #candidates() {
    return this.#entries().map((entry) => ({
      entry,
      rank: entry.rank,
      waits: entry.waits && !entry.rank.seated,
      failed: entry.failed
    }));
  }

  #seated() {
    return this.#entries().reduce((sum, entry) => sum + (entry.rank.seated ? 1 : 0), 0);
  }

  #compare(now) {
    if (now - this.#rankedAt < RANK_EVERY_MS) return;
    this.#rankedAt = now;
    swap(this.#candidates(), MAX_SOURCES, now);
  }

  /** Give free places to the sources that deserve them most. */
  #fill() {
    const now = performance.now();
    this.#compare(now);
    const all = this.#candidates();
    while (this.#seated() < MAX_SOURCES) {
      const at = next(all, now);
      if (at === all.length) break;
      const { entry } = all[at];
      seat(entry.rank, now);
      entry.waits = false;
      all[at].waits = false;
      entry.wake?.();
    }
  }

  /** Wait until this source is given a place, or the swarm closes. */
  #awaitSeat(entry) {
    if (entry.rank.seated || this.#closing.signal.aborted) return Promise.resolve();
    return new Promise((resolve) => {
      const done = () => {
        this.#closing.signal.removeEventListener('abort', done);
        entry.wake = null;
        resolve();
      };
      entry.wake = done;
      this.#closing.signal.addEventListener('abort', done, { once: true });
    });
  }

  /** Stay connected to one address until it proves false or the swarm closes. */
  async #keep(kind, address, number) {
    const { signal } = this.#closing;
    const patience = new Patience(kind);
    const entry = this.#entries().find((one) => one.kind === kind && one.address === address);
    while (!signal.aborted) {
      await this.#awaitSeat(entry);
      if (signal.aborted) return;
      let wait = 0;
      let madeRoom = false;
      const visit = { patience, isSelf: false, madeRoom: false };
      const began = performance.now();
      try {
        this.#report?.('dial', { source: number });
        await this.#use(kind, address, number, visit, entry);
        madeRoom = visit.madeRoom;
        if (!madeRoom) entry.failed = false;
      } catch (error) {
        if (signal.aborted) return;
        const last = error instanceof ForgedBlock && kind !== 'relay';
        this.#report?.('lost', { source: number, reason: String(error.message), last });
        this.emit('disconnect', error);
        if (last) return; /* A relay brings someone else next time */
        entry.failed = true;
      }
      leave(entry.rank, performance.now());
      if (madeRoom) {
        entry.failed = false;
        entry.waits = true;
      } else {
        wait = patience.next({ lasted: performance.now() - began, isSelf: visit.isSelf });
        entry.waits = false;
      }
      this.#fill();
      if (wait > 0) {
        await pause(wait, signal);
        entry.waits = true;
        this.#fill();
      }
    }
  }

  async #use(kind, address, number, visit, entry) {
    const place = {};
    this.#active.add(place);
    let source;
    try {
      source = await createSource(kind, { address, link: this.#link, runtime: this.#runtime, nearby: this.#nearby, mirror: this.#mirror, signal: this.#closing.signal });
      this.#closing.signal.addEventListener('abort', () => source.close(), { once: true });
      if (this.#closing.signal.aborted) return;
      /* Everything is asked at once, so a distant source costs one round trip and not three */
      const described = this.#describe(source);
      const mapped = source.mapsFiles ? described.then(() => source.map(this.descriptor)) : source.map();
      const greeting = [described, source.others(), mapped];
      for (const answer of greeting) answer.catch(() => {});
      const [, others, has] = await Promise.all(greeting);
      for (const other of others) this.#learn('peer', other);
      this.#report?.('connect', { source: number, others: others.length, has: this.#countOf(has) });
      this.emit('connect', { kind, address });
      this.#schedule.meet(source, has);
      await this.#pull(source, has, number, { patience: visit.patience, mayIdle: kind !== 'relay', entry, visit });
    } finally {
      visit.isSelf = await source?.isSelf?.() ?? false;
      this.#active.delete(place);
      this.#schedule?.part(source);
      source?.close();
      this.#changed();
    }
  }

  #countOf(has) { return this.descriptor.blocks.reduce((sum, { index }) => sum + (has(index) ? 1 : 0), 0); }

  async #describe(source) {
    if (this.descriptor) return;
    const bytes = await source.descriptor();
    const descriptor = await parseDescriptor(bytes, this.#link);
    if (this.descriptor) return;
    this.descriptorBytes = bytes;
    this.#schedule = new Schedule(descriptor.blocks.length, this.#store);
    this.descriptor = descriptor;
    this.#report?.('ready', {
      name: descriptor.name, size: descriptor.totalSize, signed: descriptor.publisherKey ?? null,
      blocks: descriptor.blocks.map(({ length }) => length), held: descriptor.blocks.filter(({ index }) => this.#store.has(index)).map(({ index }) => index),
      files: descriptor.files.map(({ path, offset, length }) => ({ path, offset, length }))
    });
    this.emit('ready', descriptor);
  }

  /** Keep as many questions open as the window allows, until the source fails. */
  async #pull(source, has, number, { patience, mayIdle, entry, visit }) {
    const { blocks } = this.descriptor;
    const window = new Window(blocks.reduce((most, block) => Math.max(most, block.length), 1));
    const open = new Set();
    let failure = null;
    let wait = LOOK_SOON_MS;
    let looked = performance.now();
    let usefulAt = looked;
    while (!this.#closing.signal.aborted && !failure) {
      const now = performance.now();
      this.#compare(now);
      if (entry.rank.leaves) {
        if (this.#schedule.alone(has)) stay(entry.rank, now);
        else {
          visit.madeRoom = true;
          break;
        }
      }
      const index = open.size < window.size ? this.#schedule.next(source, has) : -1;
      if (index >= 0) {
        wait = LOOK_SOON_MS;
        const asked = performance.now();
        this.#report?.('ask', { source: number, index, window: window.size });
        const job = this.#fetch(source, blocks[index], number, entry).then((bytes) => {
          usefulAt = performance.now();
          patience.gave();
          window.answered(bytes, usefulAt - asked);
        }, (error) => {
          failure ??= error;
          if (!(error instanceof ForgedBlock)) this.#report?.('unanswered', { source: number, index });
        }).finally(() => {
          this.#schedule.release(index, source);
          open.delete(job);
        });
        open.add(job);
        continue;
      }
      const isShort = open.size === 0 && !this.#schedule.isIdle;
      if (!isShort) usefulAt = performance.now();
      /* A relay may lead to somebody else who has more */
      if (!mayIdle && performance.now() - usefulAt > IDLE_MS) failure = new PudnError('the peer has nothing new');
      await Promise.race([...open, this.#change(isShort ? wait : LOOK_AGAIN_MS)]);
      /* A peer that is downloading too has more every moment. One with nothing new is asked less and less often */
      if (isShort && performance.now() - looked >= wait) {
        has = await source.map(this.descriptor);
        this.#schedule.meet(source, has);
        looked = performance.now();
        wait = Math.min(wait * 2, LOOK_AGAIN_MS);
      }
    }
    source.close();
    await Promise.all(open);
    if (failure) throw failure;
  }

  async #fetch(source, block, number, entry) {
    const bytes = await source.block(block);
    const arrived = performance.now();
    if (bytes.length === 0 && block.length > 0) throw new PudnError('the peer no longer has a block it listed');
    const sound = bytes.length === block.length && await sha256Hex(bytes) === block.digestHex;
    const isNew = !this.#store.has(block.index);
    this.#report?.('answer', {
      source: number, index: block.index, bytes: bytes.length, checking: performance.now() - arrived, result: !sound ? 'forged' : isNew ? 'kept' : 'spare'
    });
    if (!sound) throw new ForgedBlock('a peer sent a false block');
    gave(entry.rank, bytes.length);
    if (isNew) {
      await this.#store.write(block.index, bytes);
      this.emit('block', block);
      this.#changed();
    }
    return bytes.length;
  }

  #changed() {
    for (const wake of [...this.#wakers]) wake();
  }

  /** Resolves at the next change, or after `ms`. */
  #change(ms) {
    return new Promise((resolve) => {
      const wake = () => {
        clearTimeout(timer);
        this.#wakers.delete(wake);
        resolve();
      };
      const timer = setTimeout(wake, ms);
      this.#wakers.add(wake);
    });
  }

  /** One verified block, asked for ahead of everything else when it is not here. */
  async read(index, signal) {
    if (!this.#store.has(index)) {
      const began = performance.now();
      this.#schedule.want(index);
      this.#changed();
      try {
        while (!this.#store.has(index)) {
          signal?.throwIfAborted();
          this.#closing.signal.throwIfAborted();
          await this.#change(LOOK_AGAIN_MS);
        }
      } finally {
        this.#schedule.unwant(index);
        this.#report?.('wait', { index, waited: performance.now() - began });
      }
    }
    return this.#store.read(index);
  }

  /** Ask for blocks a reader will need soon. */
  expect(indexes) {
    for (const index of indexes) this.#schedule.want(index);
    this.#changed();
    return () => { for (const index of indexes) this.#schedule.unwant(index); };
  }

  wantAll() {
    this.#schedule.wantAll();
    this.#changed();
  }

  close() {
    if (!this.#closing.signal.aborted) this.#report?.('close');
    this.#closing.abort(new PudnError('the object was closed'));
    for (const entry of this.#entries()) entry.wake?.();
    this.#changed();
  }
}
