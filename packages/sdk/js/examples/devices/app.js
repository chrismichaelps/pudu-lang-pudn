// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Devices that see each other wherever they are, in any browser. The first one keeps the circle,
// and the others join it by its picture or link.

import { formatInvite, parseInvite, qrPath, readCode } from '../../src/format/index.js';
import { joinCircle, openCircle } from '../../src/peer/index.js';
import { receive } from './arrivals.js';
import { createIcon, drawPath } from './icons.js';
import { Sky } from './sky.js';
import { choose, gifts, isEmpty, isSure, pick } from './tray.js';
import { element, say } from './words.js';

const STORE = 'pudn-circle';
const page = location.href.split('#', 1)[0];
const relays = new URLSearchParams(location.search).getAll('relay');
const kept = JSON.parse(localStorage.getItem(STORE) ?? '{}');
const NAMES = [[/iPhone/, 'iPhone'], [/iPad/, 'iPad'], [/Android/, 'Android'], [/Macintosh/, 'Mac'], [/Windows/, 'Windows PC'], [/Linux/, 'Linux PC']];
let circle = null;

const keep = (facts) => localStorage.setItem(STORE, JSON.stringify(Object.assign(kept, facts)));
const guessName = () => NAMES.find(([mark]) => mark.test(navigator.userAgent))?.[1] ?? 'My device';
const linkOf = () => formatInvite({ ...parseInvite(circle.link), circle: true }, { page });

async function send(device) {
  try {
    sky.follow(device, await circle.send(device, await gifts()));
  } catch (error) {
    element('chosen').textContent = error.message;
    say(error.message);
  }
}

const sky = new Sky((device, dropped) => {
  if (dropped) {
    choose(dropped);
    void isSure().then((sure) => sure && send(device));
  } else if (isEmpty()) pick(() => void send(device));
  else void send(device);
});

function wordsAbout({ state, devices, unreachable }) {
  if (state !== 'here') return 'Looking for your devices. The one that began this has to be open.';
  if (unreachable === 0) return 'Nobody else is here yet. Add a device and it appears, wherever it is.';
  const one = unreachable === 1;
  return `${unreachable} ${devices.length > 0 ? 'more ' : ''}${one ? 'device is' : 'devices are'} here, but this one cannot send to ${one ? 'it' : 'them'}. They have to use the same relay.`;
}

function draw() {
  sky.show(circle.devices, wordsAbout(circle), circle.unreachable > 0);
  element('self-mark').textContent = circle.mark;
  element('self-mark').hidden = !circle.mark;
}

function showInvite() {
  const link = linkOf();
  const { size, path } = qrPath(link);
  element('picture').setAttribute('viewBox', `0 0 ${size} ${size}`);
  element('picture').replaceChildren(drawPath(path));
  element('code').textContent = circle.code;
  element('invite').showModal();
}

async function start() {
  const options = { name: kept.name, relays: [...relays] };
  const before = circle;
  circle = null;
  element('add').disabled = true;
  before?.close();
  try {
    circle = kept.joined ? await joinCircle(kept.joined, options) : await openCircle({ ...options, code: kept.code, page });
    if (!kept.joined) keep({ code: readCode(circle.code) });
    element('add').disabled = false;
    circle.on('change', draw);
    circle.on('guest', receive);
    draw();
  } catch (error) {
    sky.show([], error.message);
  }
}

element('name').onchange = () => { keep({ name: element('name').value.trim() || guessName() }); element('name').value = kept.name; void start(); };
element('add').onclick = showInvite;
element('close').onclick = () => element('invite').close();
element('copy').onclick = async () => {
  const url = linkOf();
  if (navigator.share) await navigator.share({ url }).catch(() => {});
  else await navigator.clipboard.writeText(url).then(() => { element('copy').textContent = 'Copied'; }, () => {});
};
element('leave').onclick = () => {
  circle.close();
  keep({ joined: undefined, code: undefined });
  location.reload();
};

/* A file that misses a device must not open in place of this page */
for (const event of ['dragover', 'drop']) addEventListener(event, (one) => one.preventDefault());
/** Any page can lead here, so only the person decides whom this device joins. */
function agrees({ name }) {
  const dialog = element('join');
  if (dialog.open) return Promise.resolve(false);
  element('join-about').textContent = `${name || 'Somebody'} invites this device. Everybody there sees its name and can offer it files.`;
  element('join-leaves').hidden = !kept.joined && !kept.code;
  dialog.returnValue = 'no';
  dialog.showModal();
  return new Promise((resolve) => dialog.addEventListener('close', () => resolve(dialog.returnValue === 'yes'), { once: true }));
}

/* An invitation opened in this page already, or behind it when it loads */
async function follow() {
  const link = location.href;
  if (!location.hash.includes('drop/v1/')) return false;
  history.replaceState(null, '', page);
  try {
    const invite = parseInvite(link);
    if (kept.joined && parseInvite(kept.joined).code === invite.code) return false;
    if (!await agrees(invite)) return false;
    keep({ joined: link, code: undefined });
    return true;
  } catch (error) {
    say(error.message);
    return false;
  }
}
addEventListener('hashchange', async () => { if (await follow()) void start(); });

if (!kept.name) keep({ name: guessName() });
element('name').value = kept.name;
await follow();
/* Two pages of one browser would take the same place from each other */
const alone = navigator.locks ? new Promise((resolve) => void navigator.locks.request(STORE, { ifAvailable: true }, (lock) => {
  resolve(lock !== null);
  return lock ? new Promise(() => {}) : null;
})) : true;
if (await alone) {
  await start();
  element('self-icon').append(createIcon(circle?.device ?? 'device'));
} else {
  sky.show([], 'Your devices are open in another tab of this browser.');
  element('add').disabled = true;
}
