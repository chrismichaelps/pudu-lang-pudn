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
import { concat } from '../crypto/bytes.js';
import { meet } from '../relay.js';
import { openChannel } from '../wire/channel.js';
import { MESSAGE } from '../wire/kinds.js';

const MARK_BYTES = 16;
const NAME_BYTES = 255;
const ASK_S = 15;
const AGAIN_MS = 500;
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

/** Show what we have, and be shown what they have. Empty when they know nothing yet. */
async function ask(runtime, dial, root, held, signal) {
  const session = await openChannel(await dial(signal), root, runtime.aead);
  const stop = () => session.close();
  signal.addEventListener('abort', stop, { once: true });
  try {
    await session.send(MESSAGE.NOTE, concat(crypto.getRandomValues(new Uint8Array(MARK_BYTES)), held));
    const { kind, body } = await session.receive();
    if (kind !== MESSAGE.NOTE || body.length < MARK_BYTES) throw new PudnError('the other end broke the rules');
    return body.slice(MARK_BYTES);
  } finally {
    signal.removeEventListener('abort', stop);
    session.close();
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

/** The best of what these ways tell, against what is held already. */
async function hear(runtime, ways, root, link, held, signal) {
  const answers = await Promise.allSettled(ways.map((dial) => ask(runtime, dial, root, held.best ?? new Uint8Array(0), signal)));
  let { best, notice } = held;
  let confirmed = false;
  let problem = answers.find(({ status }) => status === 'rejected')?.reason;
  for (const { value } of answers.filter((answer) => answer.value?.length > 0)) {
    try {
      const told = await verifyNotice(value, link.key);
      if (told.kind !== 'ended' && told.number < link.at) throw new PudnError('the answer is older than the link');
      confirmed = true;
      if (!best || noticeBeats(value, best)) [best, notice] = [value, told];
    } catch (error) {
      problem = error;
    }
  }
  return { best, notice, confirmed, problem };
}

const pause = (ms, signal) => new Promise((resolve) => {
  const done = () => { clearTimeout(timer); signal.removeEventListener('abort', done); resolve(); };
  const timer = setTimeout(done, ms);
  signal.addEventListener('abort', done, { once: true });
});

/**
 * Ask everybody the link leads to, again until one of them knows or `seconds` are over, and take the newest
 * of what the owner signed. Give back the `seen` of the last answer, and nobody can show less than that again.
 */
export async function readChannel(runtime, text, { seen, seconds = ASK_S, signal } = {}) {
  const link = parseChannelLink(text);
  const root = await placeOfChannel(link.key);
  const ways = waysTo(runtime, link, root);
  const limit = AbortSignal.any([AbortSignal.timeout(seconds * 1000), ...(signal ? [signal] : [])]);
  let held = { best: seen ?? null, notice: seen ? await verifyNotice(seen, link.key) : null, confirmed: false };
  while (!held.confirmed && !limit.aborted) {
    held = await hear(runtime, ways, root, link, held, limit);
    if (!held.confirmed) await pause(AGAIN_MS, limit);
  }
  signal?.throwIfAborted();
  if (!held.notice) throw new PudnError('nobody who was reached knows this channel', { cause: held.problem });
  return { ...newsOf(held.notice, link, held.best), confirmed: held.confirmed };
}
