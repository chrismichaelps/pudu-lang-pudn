/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Channels: links that stay while what they lead to changes. A person has some of their own and follows others. */

import { call, copy, listen, reasonOf } from './bridge.js';
import { bytes, date } from './format.js';
import { ask, askText, byId, fill, iconButton, make, menuFrom, say, setIcon } from './pieces.js';

const OPEN_MILLIS = 1500;
const panel = byId('channels-panel');
const STANDINGS = {
  empty: 'nothing published yet', preparing: 'preparing', seeking: 'looking', current: 'up to date', stale: 'not confirmed lately',
  withdrawn: 'taken back', ended: 'ended',
};
let channels = [];
let seen = '';
let waiting = null;                 /* What to do with the file or folder that is being chosen */

const attempt = async (work, done = '') => {
  try {
    await work();
    if (done) say(done);
    await refresh();
    return true;
  } catch (problem) {
    say(reasonOf(problem), true);
    return false;
  }
};
const step = (name, some = {}) => call('onChannel', { step: name, channel: '', text: '', path: '', object: '', take: true, ...some });
const nameOf = (channel) => channel.name || `Channel ${channel.key.slice(0, 8)}`;

listen('edition', (path) => {
  const publish = waiting;
  waiting = null;
  if (publish) attempt(() => publish(path), 'Published');
});

function choosePath(dialog, publish) {
  waiting = publish;
  call('choose', { dialog }).catch((problem) => say(reasonOf(problem), true));
}

async function askName() {
  return askText('New channel', 'A name for it, which followers see. Its link stays the same when you publish something newer.', { done: 'Go on', most: 60 });
}

/* Publishes an item in a channel that is picked from a menu, or in a new one */
export async function publishItem(item, showMenu) {
  await refresh().catch(() => {});
  const own = channels.filter((channel) => channel.own && channel.state !== 'ended');
  showMenu([
    ...own.map((channel) => ({ label: nameOf(channel), icon: 'channel', run: () => attempt(() => step('publish', { channel: channel.key, object: item.id }), `“${item.name}” is now current in ${nameOf(channel)}`) })),
    ...(own.length > 0 ? [null] : []),
    { label: 'New channel…', icon: 'plus', run: async () => {
      const text = await askName();
      if (text && await attempt(() => step('open', { text, object: item.id }), 'Channel made')) openChannels();
    } },
  ]);
}

async function forget(channel) {
  const loses = channel.own && channel.state !== 'ended';
  const answer = await ask(`Forget “${nameOf(channel)}”?`, loses
    ? 'Its key goes too. Unless you kept a copy, nobody can ever publish there again.'
    : 'What you downloaded from it stays.', [{ label: 'Forget', value: 'yes', danger: loses }]);
  if (answer) await attempt(() => call('forgetChannel', { channel: channel.key, loseKey: loses }));
}

async function end(channel) {
  const answer = await ask(`End “${nameOf(channel)}”?`, 'Followers are told that nothing will come any more. This cannot be taken back.', [{ label: 'End for good', value: 'yes', danger: true }]);
  if (answer) await attempt(() => step('end', { channel: channel.key }));
}

async function copyKey(channel) {
  const answer = await ask('Copy the key?', 'Whoever has it can publish in your name. Keep it in a safe place, such as a password manager.', [{ label: 'Copy', value: 'yes' }]);
  if (answer) await attempt(async () => copy(await call('channelSecret', { id: channel.key })), 'Key copied');
}

function entriesFor(channel) {
  const about = { channel: channel.key };
  const live = channel.state !== 'ended';
  const link = { label: 'Copy link', icon: 'link', run: () => attempt(() => copy(channel.link), 'Link copied. Whoever opens it follows this channel.') };
  if (channel.own) {
    return [
      link,
      ...(live ? [
        { label: 'Publish a file…', icon: 'file', run: () => choosePath('edition-file', (path) => step('publish', { ...about, path })) },
        { label: 'Publish a folder…', icon: 'folder', run: () => choosePath('edition-folder', (path) => step('publish', { ...about, path })) },
        { label: 'Take back what is current', icon: 'retry', run: () => attempt(() => step('withdraw', about)) },
        { label: 'Copy key…', icon: 'verify', run: () => copyKey(channel) },
        null,
        { label: 'End…', icon: 'close', danger: true, run: () => end(channel) },
      ] : [null]),
      { label: 'Forget…', icon: 'trash', danger: true, run: () => forget(channel) },
    ];
  }
  return [
    link,
    { label: 'Look for news', icon: 'retry', run: () => attempt(() => step('check', about)) },
    { label: 'Get what is current', icon: 'low', run: () => attempt(() => step('fetch', about), 'It is in your library') },
    { label: channel.get ? 'Only show what is new' : 'Get what is new by itself', icon: 'bolt', run: () => attempt(() => step('change', { ...about, take: !channel.get })) },
    null,
    { label: 'Forget…', icon: 'trash', danger: true, run: () => forget(channel) },
  ];
}

function lineOf(channel) {
  const root = make('li', 'entry');
  const more = iconButton('more', `More about ${nameOf(channel)}`);
  root.append(make('b', '', nameOf(channel)), make('span', 'about', [
    channel.title ? `${channel.title}${channel.bytes > 0 ? `, ${bytes(channel.bytes)}` : ''}` : '',
    channel.error || (channel.conflict ? 'its owner said two different things' : STANDINGS[channel.state] ?? channel.state),
    channel.issued > 0 ? date(channel.issued) : '',
  ].filter(Boolean).join(', ')));
  more.setAttribute('aria-haspopup', 'menu');
  more.addEventListener('click', () => menuFrom(more, entriesFor(channel)));
  root.append(more);
  return root;
}

function paint() {
  for (const [id, own] of [['channels-own', true], ['channels-followed', false]]) {
    const some = channels.filter((channel) => channel.own === own);
    fill(byId(id), some, (channel) => channel.key, (channel) => channel, lineOf);
    byId(`${id}-none`).hidden = some.length > 0;
  }
}

async function refresh() {
  const text = await call('channels');
  channels = JSON.parse(text).channels;
  if (!panel.open || text === seen) return;
  seen = text;
  paint();
}

async function poll() {
  if (!panel.open) return;
  await refresh().catch((problem) => say(reasonOf(problem), true));
  setTimeout(poll, OPEN_MILLIS);
}

export function openChannels(link = '') {
  byId('follow-link').value = link;
  if (panel.open) return;
  seen = '';
  panel.showModal();
  poll();
  (link ? byId('follow-link') : panel).focus();
}

byId('follow-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  const text = byId('follow-link').value.trim();
  if (text && await attempt(() => step('follow', { text, take: byId('follow-take').checked }), 'You follow it now')) byId('follow-link').value = '';
});
for (const [id, dialog] of [['channel-file', 'edition-file'], ['channel-folder', 'edition-folder']]) {
  byId(id).addEventListener('click', async () => {
    const text = await askName();
    if (text) choosePath(dialog, (path) => step('open', { text, path }));
  });
}
byId('channel-restore').addEventListener('click', async () => {
  const text = await askText('Use a key', 'The key of a channel that you made on another computer.', { done: 'Restore', most: 200 });
  if (text) await attempt(() => step('restore', { text }), 'Channel restored');
});
setIcon(byId('channels-close'), 'close', 'Close');
byId('channels-close').addEventListener('click', () => panel.close());
