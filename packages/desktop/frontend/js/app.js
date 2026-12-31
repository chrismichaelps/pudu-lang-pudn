/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Starts the page and connects its parts. */

import { call, frame, listen, reasonOf } from './bridge.js';
import { openChannels, publishItem } from './channels.js';
import * as choosing from './choose.js';
import * as details from './details.js';
import { clearFinder, find, show } from './finder.js';
import { rootOf } from './format.js';
import { chooseAll, chooseNone, chosenItems, connect, follow, glow, itemOf, refresh, removeMany, turnAll } from './library.js';
import * as notices from './notices.js';
import { openPeople, sendItems, start as startPeople } from './people.js';
import { byId, closeMenu, isMenuOpen, make, say, setIcon } from './pieces.js';
import * as player from './player.js';
import * as settings from './settings.js';
import * as tools from './tools.js';
import { kindOfLink } from './view.js';

const POLL_MILLIS = 600;
const VOLUME_STEP = 0.05;
const LINK = /pudn:\/\/\S+/;
let forward = null;

const isTyping = () => document.activeElement?.matches('input:not([type="range"], [type="checkbox"]), select');
const isAsking = () => Boolean(document.querySelector('dialog[open]'));

/* A new download whose files are to be chosen first is asked about */
function askAbout(items) {
  if (settings.preferences()?.chooseFirst) choosing.chooseFor(items.filter((item) => item?.downloaded && item.doneBytes === 0).map((item) => item.id));
}

/* What a link leads to says who takes care of it */
const OPENERS = {
  person: (link) => openPeople(null, link),
  channel: (link) => openChannels(link),
};

async function add(text) {
  const open = OPENERS[kindOfLink(text)];
  if (open) {
    byId('add-panel').close();
    open(text);
    return null;
  }
  const item = await call('add', { text });
  await refresh();
  askAbout([item]);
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
    details.itemsChanged();
    choosing.itemsChanged();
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

function play(item, file) {
  follow(item.id);
  player.play(item, file);
  glow(item);
  paintHistory();
}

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

connect({
  play,
  watch: openTools,
  details: details.openDetails,
  send: sendItems,
  publish: publishItem,
  finished: notices.finished,
  painted(totals) {
    show(totals);
    if (totals) notices.count(totals);
  },
});
settings.onChange(() => show(null));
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

let floating = false;
async function toggleFloat() {
  floating = !floating;
  await frame.setAlwaysOnTop(floating);
  say(floating ? 'PUDN stays above other windows' : 'PUDN no longer stays on top');
}

const KEY_HELP = [
  ['⌘ click', 'Choose items one by one'], ['⇧ click', 'Choose everything in between'], ['⌘ A', 'Choose everything'], ['Delete', 'Remove what is chosen'],
  ['Space', 'Play or pause'], ['← →', 'Back or forward 5 seconds'], ['J L', 'Back or forward 10 seconds'], ['↑ ↓', 'Volume'],
  ['M', 'Mute'], ['F', 'Full screen'], ['C', 'Subtitles'], ['N P', 'Next or previous file'], ['< >', 'Slower or faster'], ['Esc', 'Back to the library'],
];

function openKeys() {
  byId('keys').replaceChildren(...KEY_HELP.flatMap(([keys, what]) => [make('dt', '', keys), make('dd', '', what)]));
  if (!byId('keys-panel').open) byId('keys-panel').showModal();
}

/* What the program tells the page */

async function added({ ids, problems, links }) {
  for (const problem of problems) say(problem, true);
  if (ids.length > 0) {
    await refresh();
    askAbout(ids.map(itemOf));
  }
  for (const link of links) await add(link);
}
listen('added', added);

/* What the system or another copy of the app left is taken once the page can say so */
const collect = () => call('collect').then(added, (problem) => say(reasonOf(problem), true));
listen('waiting', collect);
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
  settings: () => settings.openSettings(),
  people: () => !isAsking() && openPeople(),
  channels: () => !isAsking() && openChannels(),
  find: () => !player.isOpen() && !tools.isOpen() && !isAsking() && find(),
  details: () => {
    const item = player.isOpen() ? player.playing() : chosenItems()[0];
    if (item && !isAsking()) details.openDetails(item);
    else if (!item) say('Choose an item first.');
  },
  slow: () => settings.turnSlow(),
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

const LIBRARY_KEYS = {
  Escape: () => chooseNone() || clearFinder(),
  Delete: () => chosenItems().length > 0 && removeMany(chosenItems()),
  Backspace: () => chosenItems().length > 0 && removeMany(chosenItems()),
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
  const inLibrary = !player.isOpen() && !tools.isOpen() && !isAsking() && !isTyping();
  if (inLibrary && event.key === 'a' && (event.metaKey || event.ctrlKey)) {
    chooseAll();
    event.preventDefault();
    return;
  }
  if (inLibrary && LIBRARY_KEYS[event.key]) {
    LIBRARY_KEYS[event.key]();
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
    add(link).then((item) => item && say('Added to your library'), (problem) => say(reasonOf(problem), true));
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
setIcon(byId('open-people'), 'send');
setIcon(byId('open-channels'), 'channel');
setIcon(byId('open-add'), 'plus');
byId('go-back').addEventListener('click', goBack);
byId('go-forward').addEventListener('click', goForward);
byId('open-add').addEventListener('click', () => openAdd());
byId('open-settings').addEventListener('click', settings.openSettings);
byId('open-people').addEventListener('click', () => openPeople());
byId('open-channels').addEventListener('click', () => openChannels());
byId('drop').addEventListener('click', () => openAdd());
byId('share-files').addEventListener('click', () => choose('files'));
byId('share-folder').addEventListener('click', () => choose('folder'));
if (!navigator.platform.startsWith('Mac')) document.body.classList.add('no-lights');
player.setUp();
frame.state().catch(() => {});
settings.load().catch((problem) => say(reasonOf(problem), true)).then(collect);
startPeople();
poll();
