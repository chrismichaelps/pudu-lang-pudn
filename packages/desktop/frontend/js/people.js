/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Sending to somebody and receiving from them, with a code, to people met before, and between a person's own devices. */

import { call, copy, listen, notify, reasonOf } from './bridge.js';
import { baseName, bytes } from './format.js';
import { askText, byId, fill, iconButton, make, menuFrom, say, setIcon } from './pieces.js';

const OPEN_MILLIS = 1000;
const REST_MILLIS = 3000;
const SHORT_CODE = 14;
const panel = byId('people-panel');
/* What is happening, seen by the one who sends and by the one who receives */
const GIVING = { greeting: 'connecting', asking: 'asking you', waiting: 'waiting for a yes', moving: 'sending', passed: 'sent', delivered: 'sent', declined: 'declined', failed: 'did not work' };
const TAKING = { ...GIVING, waiting: 'waiting', moving: 'receiving', passed: 'received', delivered: 'received' };

/* While these last, a person can still stop what goes to the wrong one */
const OPEN = new Set(['greeting', 'asking', 'waiting', 'moving']);
const PURPOSES = { give: 'Send them this code', take: 'Tell them this code', meet: 'Enter this on your other device' };
let board = { name: '', drops: [], contacts: [] };
let gift = null;                    /* What is about to be sent: { paths, objects, names } */
const told = new Set();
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
const answer = (name, id, { text = '', on = false } = {}) => call('answer', { answer: name, id, text, on });

async function meet(way, to = '', kept = null) {
  const sent = await attempt(() => call('meet', {
    way,
    to,
    paths: kept?.paths ?? [],
    objects: kept?.objects ?? [],
    note: kept ? byId('gift-note').value : '',
    many: way === 'gather' || way === 'join' || byId('gift-many').checked,
    confirm: false,
    remember: byId('gift-remember').checked,
  }));
  if (sent && kept) setGift(null);
  return sent;
}

function setGift(next) {
  gift = next;
  byId('gift').hidden = !gift;
  byId('no-gift').hidden = Boolean(gift);
  byId('gift-names').textContent = gift ? gift.names.slice(0, 3).join(', ') + (gift.names.length > 3 ? ` and ${gift.names.length - 3} more` : '') : '';
  byId('gift-note').value = '';
  if (panel.open) paint();
}

/* A code that somebody gave may be for either way; without something to send it is for receiving */
export function openPeople(next = null, code = '') {
  setGift(next);
  byId('take-from').value = next ? '' : code;
  byId('give-to').value = next ? code : '';
  if (!panel.open) panel.showModal();
  (code ? byId('take-from') : panel).focus();
  refresh();
}

export const sendItems = (items) => openPeople({ paths: [], objects: items.map((item) => item.id), names: items.map((item) => item.name) });
listen('gift', (paths) => openPeople({ paths, objects: [], names: paths.map(baseName) }));

const textButton = (label, run, kind = '') => {
  const button = make('button', `pill small ${kind}`.trim(), label);
  button.type = 'button';
  button.addEventListener('click', run);
  return button;
};

const linkButton = (label, run) => {
  const button = make('button', 'link', label);
  button.type = 'button';
  button.addEventListener('click', run);
  return button;
};

const contactOf = (drop) => (drop.contact ? board.contacts.find((each) => each.id === drop.contact) : undefined);

/* A name on the left, what there is to say about it, and on the right what can be done */
function personLine(name) {
  const root = make('li', 'entry');
  const about = make('span', 'about');
  root.append(make('b', '', name), about);
  return { root, about };
}

/* Somebody at the other end. Digits that both screens show alike tell that nobody sits in between. */
function guestLine(guest, drop) {
  const { root, about } = personLine(guest.name || contactOf(drop)?.name || 'Somebody');
  const words = drop.way === 'take' ? TAKING : GIVING;
  const size = guest.items.reduce((sum, item) => sum + item.bytes, 0);
  const what = guest.items.length === 0 ? '' : `${guest.items[0].name}${guest.items.length > 1 ? ` and ${guest.items.length - 1} more` : ''}, ${bytes(size)}`;
  root.classList.toggle('bad', Boolean(guest.error));
  root.refresh = (now) => {
    const part = now.state === 'moving' && size > 0 ? ` ${Math.floor(Math.min(1, now.movedBytes / size) * 100)}%` : '';
    about.textContent = [what, now.error || `${words[now.state] ?? now.state}${part}`].filter(Boolean).join(', ');
  };
  if (guest.state === 'asking') {
    root.append(
      textButton('No', () => attempt(() => answer('decline', guest.id))),
      textButton('Accept', () => attempt(() => answer('accept', guest.id, { on: byId('gift-remember').checked })), 'strong'),
    );
  }
  if (guest.note) root.append(make('q', '', guest.note));
  if (guest.check && OPEN.has(guest.state)) root.append(make('p', 'digits', `${guest.check} should be on their screen too`));
  return root;
}

function dropLine(drop) {
  const root = make('li', 'code-entry');
  const contact = contactOf(drop);
  const own = drop.hosts && drop.code;
  const line = make('div', 'code-line');
  const guests = make('ul', 'plain');
  const link = drop.link || drop.code;
  root.append(make('p', 'hint', own ? PURPOSES[drop.way] : `Looking for ${contact?.name || 'them'}`));
  line.append(own ? make('code', drop.code.length > SHORT_CODE ? 'long' : '', drop.code) : make('span'));
  if (own) line.append(linkButton('Copy link', () => copy(link).then(() => say('Link copied'), (problem) => say(reasonOf(problem), true))));
  line.append(linkButton(drop.way === 'meet' ? 'Unlink' : 'Close', () => attempt(() => answer('close', drop.id))));
  root.append(line);
  if (drop.error) root.append(make('p', 'fault', drop.error));
  root.append(guests);
  root.refresh = (now) => fill(guests, now.guests, (guest) => guest.id, ({ movedBytes, ...rest }) => rest, (guest) => guestLine(guest, now));
  return root;
}

function deviceLine(device) {
  const { root } = personLine(device.name || 'A device');
  if (gift) root.append(linkButton('Send', () => meet('device', device.id, gift)));
  if (device.hosts) root.append(linkButton('Remove', () => attempt(() => answer('remove', device.circle, { text: device.id }))));
  return root;
}

function contactLine(contact) {
  const { root, about } = personLine(contact.name || 'Somebody');
  const more = iconButton('more', `More about ${contact.name || 'this person'}`);
  about.textContent = contact.trusted ? 'may send without asking' : '';
  more.setAttribute('aria-haspopup', 'menu');
  more.addEventListener('click', () => menuFrom(more, [
    { label: 'Rename…', icon: 'tag', run: async () => {
      const text = await askText('Rename', 'Only you see this name.', { value: contact.name ?? '', most: 60 });
      if (text) attempt(() => answer('rename', contact.id, { text }));
    } },
    { label: contact.trusted ? 'Ask me first' : 'Accept without asking', icon: 'verify', run: () => attempt(() => answer('trust', contact.id, { on: !contact.trusted })) },
    { label: 'Forget', icon: 'trash', danger: true, run: () => attempt(() => answer('forget', contact.id)) },
  ]));
  if (gift) root.append(linkButton('Send', () => meet('contact', contact.id, gift)));
  root.append(more);
  return root;
}

const idOf = (thing) => thing.id;

function paint() {
  const circles = board.drops.filter((drop) => drop.way === 'meet');
  const others = board.drops.filter((drop) => drop.way !== 'meet');
  const shapeOfDrop = ({ guests, devices, ...rest }) => rest;
  const withGift = (thing) => [thing, Boolean(gift)];
  byId('people-rename').textContent = board.name || 'Add your name';
  byId('people-known-as').hidden = !board.name;
  fill(byId('people-drops'), others, idOf, shapeOfDrop, dropLine);
  fill(byId('people-circles'), circles, idOf, shapeOfDrop, dropLine);
  fill(byId('people-devices'), circles.flatMap((drop) => (drop.devices ?? []).map((device) => ({ ...device, circle: drop.id, hosts: drop.hosts }))), idOf, withGift, deviceLine);
  fill(byId('people-contacts'), board.contacts, idOf, withGift, contactLine);
  byId('circle-form').hidden = circles.length > 0;
  byId('people-known').hidden = board.contacts.length === 0;
}

/* Somebody who waits for an answer is shown at once, and told of when the window is behind others */
function announce() {
  for (const guest of board.drops.flatMap((drop) => drop.guests)) {
    if (guest.state !== 'asking' || told.has(guest.id)) continue;
    told.add(guest.id);
    const words = `${guest.name || 'Somebody'} wants to send you ${guest.items.length === 1 ? guest.items[0].name : `${guest.items.length} things`}`;
    if (!document.hasFocus()) notify(`guest:${guest.id}`, 'PUDN', words).catch(() => {});
    if (!document.querySelector('dialog[open]')) openPeople();
    else if (!panel.open) say(words);
  }
}

async function refresh() {
  const text = await call('board');
  board = JSON.parse(text);
  announce();
  if (panel.open) paint();
}

async function poll() {
  await refresh().catch(() => {});
  setTimeout(poll, panel.open ? OPEN_MILLIS : REST_MILLIS);
}

const choose = (dialog) => call('choose', { dialog }).catch((problem) => say(reasonOf(problem), true));
byId('gift-files').addEventListener('click', () => choose('gift-files'));
byId('gift-folder').addEventListener('click', () => choose('gift-folder'));
byId('gift-none').addEventListener('click', () => {
  setGift(null);
  refresh();
});
byId('give-code').addEventListener('click', () => meet('give', '', gift));
byId('take-code').addEventListener('click', () => meet('take'));
byId('circle-open').addEventListener('click', () => meet('gather'));

/* The three places to type a code */
const FORMS = [['give-form', 'give-to', 'visit', () => gift], ['take-form', 'take-from', 'visit', () => null], ['circle-form', 'circle-to', 'join', () => null]];
for (const [form, field, way, given] of FORMS) {
  byId(form).addEventListener('submit', async (event) => {
    event.preventDefault();
    const to = byId(field).value.trim();
    if (!to) byId(field).focus();
    else if (await meet(way, to, given())) byId(field).value = '';
  });
}
setIcon(byId('people-close'), 'close', 'Close');
byId('people-close').addEventListener('click', () => panel.close());
byId('people-rename').addEventListener('click', async () => {
  const text = await askText('Your name', 'People you meet see it.', { value: board.name, most: 60 });
  if (text !== null) await attempt(() => answer('introduce', '', { text }));
});
export const start = () => poll();
