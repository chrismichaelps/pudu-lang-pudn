/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Starts the page and connects its parts. */

import { call, frame, listen, reasonOf } from './bridge.js';
import { bytes, networkText, rootOf } from './format.js';
import { follow, glow, itemOf, onPlay, onWatch, refresh, turnAll } from './library.js';
import { byId, closeMenu, isMenuOpen, make, say, setIcon } from './pieces.js';
import * as player from './player.js';
import * as tools from './tools.js';

const POLL_MILLIS = 600;
const VOLUME_STEP = 0.05;
const MEGABYTE = 1_000_000;
const LINK = /pudn:\/\/\S+/;
let forward = null;

const isTyping = () => document.activeElement?.matches('input:not([type="range"], [type="checkbox"])');
const isAsking = () => Boolean(document.querySelector('dialog[open]'));

async function add(text) {
  const item = await call('add', { text });
  await refresh();
  return item;
}

async function addMany(texts) {
  for (const text of texts) await add(text).catch((problem) => say(reasonOf(problem), true));
}

/* Library poll: one at a time, and never a second one while the first is late */
async function poll() {
  try {
    await refresh();
    player.itemsChanged();
  } catch (problem) {
    say(reasonOf(problem), true);
    await new Promise((resolve) => { setTimeout(resolve, 4000); });
  }
  setTimeout(poll, document.hidden && !player.isOpen() ? POLL_MILLIS * 4 : POLL_MILLIS);
}

/* Going back and forward between the library and the last thing played */
function paintHistory() {
  byId('go-back').disabled = !tools.isOpen() && !player.isOpen();
  byId('go-forward').disabled = tools.isOpen() || player.isOpen() || !forward || !itemOf(forward.item.id);
}

onPlay((item, file) => {
  follow(item.id);
  player.play(item, file);
  glow(item);
  paintHistory();
});

/* The tools lie over whatever was open, so leaving them shows it again */
function openTools(item = player.playing()) {
  if (isAsking()) return;
  closeMenu();
  tools.open(item ? rootOf(item) : '');
  paintHistory();
}

function goBack() {
  if (tools.isOpen()) tools.leave();
  else player.leave();
}

onWatch(openTools);
tools.onLeave(paintHistory);

player.onLeave((last) => {
  forward = last;
  follow('');
  paintHistory();
});

function goForward() {
  if (byId('go-forward').disabled) return;
  follow(forward.item.id);
  player.play(itemOf(forward.item.id), forward.file);
  paintHistory();
}

/* Panels */

function openAdd(link = '') {
  byId('add-link').value = link;
  byId('add-fault').textContent = '';
  if (!byId('add-panel').open) byId('add-panel').showModal();
  byId('add-link').focus();
}

byId('add-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  const text = byId('add-link').value.trim();
  if (!text) return;
  try {
    await add(text);
    byId('add-panel').close();
  } catch (problem) {
    byId('add-fault').textContent = reasonOf(problem);
  }
});

function choose(dialog) {
  byId('add-panel').close();
  call('choose', { dialog }).catch((problem) => say(reasonOf(problem), true));
}

const limitText = (rate) => (rate > 0 ? String(rate / MEGABYTE) : '');
const limitOf = (id) => Math.round((Number(byId(id).value) || 0) * MEGABYTE);

/* The end of a path says which folder it is, so that is the part in view */
function showFolder(path) {
  const field = byId('set-folder');
  field.value = path;
  requestAnimationFrame(() => { field.scrollLeft = field.scrollWidth; });
}

async function openSettings() {
  const saved = await call('preferences');
  byId('set-down').value = limitText(saved.downloadLimit);
  byId('set-up').value = limitText(saved.uploadLimit);
  byId('set-announce').checked = saved.announce;
  byId('set-place').checked = saved.leaveOutPlace;
  byId('set-relay').value = saved.relay;
  byId('settings-fault').textContent = '';
  byId('network-state').textContent = await call('network').then(networkText, () => '');
  if (!byId('settings-panel').open) byId('settings-panel').showModal();
  showFolder(saved.downloadDir);
}

byId('settings-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  try {
    const saved = await call('setPreferences', {
      downloadDir: byId('set-folder').value,
      downloadLimit: limitOf('set-down'),
      uploadLimit: limitOf('set-up'),
      announce: byId('set-announce').checked,
      leaveOutPlace: byId('set-place').checked,
      relay: byId('set-relay').value.trim(),
    });
    byId('settings-panel').close();
    say(saved.downloadLimit > 0 ? `Saved. Downloads stay under ${bytes(saved.downloadLimit)}/s.` : 'Settings saved');
  } catch (problem) {
    byId('settings-fault').textContent = reasonOf(problem);
  }
});

let floating = false;
async function toggleFloat() {
  floating = !floating;
  await frame.setAlwaysOnTop(floating);
  say(floating ? 'PUDN stays above other windows' : 'PUDN no longer stays on top');
}

const KEY_HELP = [
  ['Space', 'Play or pause'], ['← →', 'Back or forward 5 seconds'], ['J L', 'Back or forward 10 seconds'], ['↑ ↓', 'Volume'],
  ['M', 'Mute'], ['F', 'Full screen'], ['C', 'Subtitles'], ['N P', 'Next or previous file'], ['< >', 'Slower or faster'], ['Esc', 'Back to the library'],
];

function openKeys() {
  byId('keys').replaceChildren(...KEY_HELP.flatMap(([keys, what]) => [make('dt', '', keys), make('dd', '', what)]));
  if (!byId('keys-panel').open) byId('keys-panel').showModal();
}

/* What the program tells the page */

listen('added', ({ ids, problems }) => {
  for (const problem of problems) say(problem, true);
  if (ids.length > 0) refresh();
});
listen('folder', showFolder);
listen('pudu:window-state', (state) => player.fullscreenChanged(Boolean(state.fullscreen)));
listen('pudu:drop', ({ phase, paths }) => {
  const over = phase === 'enter' || phase === 'over';
  byId('landing').hidden = !over;
  document.body.classList.toggle('dragging', over);
  if (phase === 'drop' && paths.length > 0) {
    tools.leave();
    player.leave();
    addMany(paths);
  }
});

const MENU = {
  'paste-link': () => openAdd(),
  'share-files': () => choose('files'),
  'share-folder': () => choose('folder'),
  settings: () => openSettings(),
  fullscreen: () => player.setFullscreen(!document.body.classList.contains('no-lights')),
  back: () => goBack(),
  forward: () => goForward(),
  float: () => toggleFloat(),
  toggle: () => player.toggle(),
  next: () => player.step(1),
  previous: () => player.step(-1),
  'skip-forward': () => player.isOpen() && player.seekBy(10),
  'skip-back': () => player.isOpen() && player.seekBy(-10),
  faster: () => player.isOpen() && player.stepSpeed(1),
  slower: () => player.isOpen() && player.stepSpeed(-1),
  subtitles: () => player.captionsMenu(),
  'resume-all': () => turnAll(true),
  'pause-all': () => turnAll(false),
  tools: () => (tools.isOpen() ? tools.leave() : openTools()),
  shortcuts: () => openKeys(),
};
listen('menu', (name) => MENU[name]?.());

/* Keys */

const PLAYER_KEYS = {
  ' ': player.toggle,
  k: player.toggle,
  ArrowLeft: () => player.seekBy(-5),
  ArrowRight: () => player.seekBy(5),
  j: () => player.seekBy(-10),
  l: () => player.seekBy(10),
  ArrowUp: () => player.setVolume(byId('video').volume + VOLUME_STEP),
  ArrowDown: () => player.setVolume(byId('video').volume - VOLUME_STEP),
  f: () => byId('fullscreen').click(),
  m: () => byId('mute').click(),
  c: player.captionsMenu,
  n: () => player.step(1),
  p: () => player.step(-1),
  '<': () => player.stepSpeed(-1),
  '>': () => player.stepSpeed(1),
  Escape: () => (document.body.classList.contains('no-lights') ? player.setFullscreen(false) : player.leave()),
  Backspace: player.leave,
};

addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && isMenuOpen()) {
    closeMenu();
    event.preventDefault();
    return;
  }
  if (event.key === 'Escape' && tools.isOpen() && !isAsking()) {
    tools.leave();
    event.preventDefault();
    return;
  }
  if (event.metaKey || event.ctrlKey || event.altKey || isTyping() || isAsking() || tools.isOpen() || !player.isOpen()) return;
  /* Space and Enter belong to a button that has the focus */
  if (event.key === ' ' && document.activeElement?.matches('button')) document.activeElement.blur();
  const run = PLAYER_KEYS[event.key];
  if (!run) return;
  event.preventDefault();
  run();
});

addEventListener('paste', (event) => {
  if (isTyping()) return;
  const text = event.clipboardData.getData('text/plain').trim();
  const link = text.match(LINK)?.[0];
  if (link) {
    add(link).then(() => say('Added to your library'), (problem) => say(reasonOf(problem), true));
  } else if (text) {
    openAdd(text.slice(0, 200));
    byId('add-fault').textContent = 'A PUDN link starts with pudn://';
  }
});

/* A file dropped on the page must never replace it */
for (const name of ['dragover', 'drop']) addEventListener(name, (event) => event.preventDefault());

setIcon(byId('go-back'), 'back');
setIcon(byId('go-forward'), 'forward');
setIcon(byId('open-settings'), 'settings');
setIcon(byId('open-add'), 'plus');
byId('go-back').addEventListener('click', goBack);
byId('go-forward').addEventListener('click', goForward);
byId('open-add').addEventListener('click', () => openAdd());
byId('open-settings').addEventListener('click', openSettings);
byId('drop').addEventListener('click', () => openAdd());
byId('share-files').addEventListener('click', () => choose('files'));
byId('share-folder').addEventListener('click', () => choose('folder'));
byId('pick-folder').addEventListener('click', () => choose('downloads'));
byId('settings-cancel').addEventListener('click', () => byId('settings-panel').close());
if (!navigator.platform.startsWith('Mac')) document.body.classList.add('no-lights');
player.setUp();
frame.state().catch(() => {});
poll();
