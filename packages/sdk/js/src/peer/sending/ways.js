// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the two ways things go. Each takes the conversation from the greeting to the moment
// the links are passed on, and returns what follows the transfer.

import { formatLink } from '../../format/link/format.js';
import { parseLink } from '../../format/link/parse.js';
import { describe, isAsOffered, isSealed, readOffer } from './offer.js';
import { TalkEnd } from './line.js';

const TELL_MS = 1000;

async function decided(line, guest) {
  const answer = await line.during(guest.ask());
  if (!answer) {
    await line.say('no');
    throw new TalkEnd('declined');
  }
  guest.update({ state: 'waiting' });
  return answer;
}

async function give(line, guest, { gifts, note, confirm }) {
  const items = await line.during(Promise.all(gifts.created.map(describe)));
  guest.update({ state: 'waiting', items });
  if (confirm) await decided(line, guest);
  await line.say('offer', { remember: false, items, ...(note ? { note } : {}) });
  await line.expect('yes');
  await line.say('links', { links: await line.during(gifts.links()) });
  return async () => {
    guest.update({ state: 'moving' });
    for (let done = false; !done;) {
      const { say, bytes } = await line.hear();
      done = say === 'done';
      guest.update({ state: done ? 'delivered' : 'moving', movedBytes: Number(bytes) || 0 });
    }
  };
}

/** Only relays that this end uses already, so a giver cannot send it anywhere else. */
function safeLink(text, relays) {
  const link = parseLink(text);
  return { ...link, peers: [], sources: [], relays: link.relays.filter((relay) => relays.includes(relay)) };
}

async function openAll(texts, guest, { relays, open, signal }, { store }) {
  const objects = [];
  try {
    if (!Array.isArray(texts) || texts.length !== guest.items.length) throw new TalkEnd('refused');
    for (const [index, item] of guest.items.entries()) {
      const link = safeLink(texts[index], relays);
      if (!await isSealed(item, link)) throw new TalkEnd('refused');
      const object = await open(formatLink(link), { relays, signal, ...(store ? { store: await store(item, index) } : {}) });
      objects.push(object);
      if (!isAsOffered(item, object)) throw new TalkEnd('refused');
    }
    return objects;
  } catch (cause) {
    for (const object of objects) object.close();
    if (signal.aborted) throw cause;
    throw new TalkEnd('refused', 'What they sent could not be taken.');
  }
}

async function take(line, guest, options) {
  guest.update({ state: 'waiting' });
  const offer = readOffer(await line.expect('offer'));
  if (!offer) throw new TalkEnd('broken', 'The line broke.');
  guest.update(offer);
  const wanted = options.takeUpTo !== null && guest.totalBytes <= options.takeUpTo ? {} : await decided(line, guest);
  await line.say('yes', { remember: false });
  const { links } = await line.expect('links');
  const moved = () => guest.objects.reduce((total, { doneBytes }) => total + doneBytes, 0);
  const tell = (say) => line.say(say, { bytes: moved() }).catch(() => {});
  return async () => {
    const pulse = setInterval(() => void tell('moving'), TELL_MS);
    try {
      guest.update({ state: 'moving', objects: await openAll(links, guest, options, wanted) });
      for (const object of guest.objects) object.on('progress', () => guest.update({ movedBytes: moved() }));
      await Promise.all(guest.objects.map((object) => object.download({ signal: options.signal })));
    } finally {
      clearInterval(pulse);
    }
    await tell('done');
    guest.update({ state: 'delivered', movedBytes: moved() });
  };
}

const WAYS = { give: { talk: give, other: 'take' }, take: { talk: take, other: 'give' } };

/** Make the way that this end of a conversation goes. */
export const createWay = (kind) => WAYS[kind];
