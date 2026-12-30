// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Reading what is current on a channel, with no session and nothing kept.

import { PudnError } from '../../content/problem.js';
import { parseChannelLink, placeOfChannel } from '../../format/channel/link.js';
import { noticeBeats, verifyNotice } from '../../format/channel/notice.js';
import { cleanText } from '../../format/encoding/clean.js';
import { OBJECT_ID_PREFIX } from '../../format/limits.js';
import { formatLink } from '../../format/link/format.js';
import { isPortableName } from '../../format/path.js';
import { meet } from '../relay.js';
import { bindTo } from '../wire/bind.js';
import { openChannel } from '../wire/channel.js';
import { MESSAGE } from '../wire/kinds.js';

const MARK_BYTES = 16;
const NAME_BYTES = 255;
const ASK_S = 15;
const AGAIN_MS = 500;
/* Once somebody answered, how long the others may still take to know better */
const OTHERS_MS = 1000;
/* A relay leads to anybody who knows the channel, and one of them may be behind */
const ASKED_AT_RELAY = 2;

/** Every way to somebody who knows the channel. */
function waysTo(runtime, { peers, relays }, root) {
  const ways = [
    ...(runtime.canDial ? peers.map((peer) => (signal) => runtime.dialPeer(peer, signal)) : []),
    ...Array(ASKED_AT_RELAY).fill(relays).flat().map((relay) => (signal) => meet((s) => runtime.dialRelay(relay, s), root, signal))
  ];
  if (ways.length === 0) throw new PudnError('the link of the channel names nobody who can be reached from here');
  return ways;
}

/**
 * What they have, empty when they know nothing yet. We never show what we hold: whoever is shown
 * something newer gives it back, and that would look as if they had known it.
 */
async function ask(runtime, dial, root, signal) {
  const carrier = await dial(signal);
  const release = bindTo(signal, carrier);
  try {
    const session = await openChannel(carrier, root, runtime.aead);
    await session.send(MESSAGE.NOTE, crypto.getRandomValues(new Uint8Array(MARK_BYTES)));
    const { kind, body } = await session.receive();
    if (kind !== MESSAGE.NOTE || body.length < MARK_BYTES) throw new PudnError('the other end broke the rules');
    return body.slice(MARK_BYTES);
  } finally {
    release();
    carrier.close();
  }
}

function stateOf({ kind, expires }) {
  return kind === 'current' && Date.now() / 1000 >= expires ? 'stale' : kind;
}

function newsOf(notice, link, seen) {
  const { kind, key, number, issued, expires, root, meta, bytes, files, title } = notice;
  const name = cleanText(notice.name, NAME_BYTES) || link.name;
  const base = { key, state: stateOf(notice), name, number, issued, expires, seen };
  if (kind !== 'current') return base;
  return {
    ...base, objectId: OBJECT_ID_PREFIX + root, title: cleanText(title, NAME_BYTES), bytes, files,
    link: formatLink({ merkleRoot: root, meta, name: isPortableName(title) ? title : null, peers: link.peers, relays: link.relays })
  };
}

const pause = (ms, signal) => new Promise((resolve) => {
  const done = () => { clearTimeout(timer); signal.removeEventListener('abort', done); resolve(); };
  const timer = setTimeout(done, ms);
  signal.addEventListener('abort', done, { once: true });
  if (signal.aborted) done();
});

/** The best that was signed so far, and whether somebody knew no less than that by themselves. */
class Hearing {
  #link;
  best = null;
  notice = null;
  confirmed = false;
  problem;

  constructor(link) { this.#link = link; }

  async remember(seen) {
    this.notice = await verifyNotice(seen, this.#link.key);
    this.best = seen;
  }

  async take(value) {
    const told = await verifyNotice(value, this.#link.key);
    if (told.kind !== 'ended' && told.number < this.#link.at) throw new PudnError('the answer is older than the link');
    if (this.best && noticeBeats(this.best, value)) throw new PudnError('the answer is older than what was seen before');
    [this.best, this.notice, this.confirmed] = [value, told, true];
  }
}

/** Ask one way until it knows no less than we do. The others go on meanwhile, whatever this one does. */
async function follow(runtime, dial, root, hearing, signal) {
  while (!signal.aborted) {
    try {
      const value = await ask(runtime, dial, root, signal);
      if (value.length > 0) return await hearing.take(value);
    } catch (error) {
      if (!signal.aborted) hearing.problem = error;
    }
    if (hearing.confirmed) return undefined;
    await pause(AGAIN_MS, signal);
  }
  return undefined;
}

/**
 * Ask everybody the link leads to, again until one of them knows no less than `seen` or `seconds` are over, and take the newest
 * of what the owner signed. Give back the `seen` of the last answer, and nobody can show less than that again.
 */
export async function readChannel(runtime, text, { seen, seconds = ASK_S, signal } = {}) {
  const link = parseChannelLink(text);
  const root = await placeOfChannel(link.key);
  const ways = waysTo(runtime, link, root);
  const hearing = new Hearing(link);
  if (seen) await hearing.remember(seen);
  const enough = new AbortController();
  const limit = AbortSignal.any([AbortSignal.timeout(seconds * 1000), enough.signal, ...(signal ? [signal] : [])]);
  const over = new Promise((resolve) => {
    if (limit.aborted) resolve();
    else limit.addEventListener('abort', resolve, { once: true });
  });
  let last;
  const asked = ways.map(async (dial) => {
    await follow(runtime, dial, root, hearing, limit);
    if (hearing.confirmed) last ??= setTimeout(() => enough.abort(), OTHERS_MS);
  });
  await Promise.race([Promise.all(asked), over]);
  clearTimeout(last);
  enough.abort();
  signal?.throwIfAborted();
  if (!hearing.notice) throw new PudnError('nobody who was reached knows this channel', { cause: hearing.problem });
  return { ...newsOf(hearing.notice, link, hearing.best), confirmed: hearing.confirmed };
}
