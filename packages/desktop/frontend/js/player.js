/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The player: video edge to edge, controls that leave when nobody needs them. */

import { call, frame, reasonOf } from './bridge.js';
import { baseName, bytes, clock, peers, playlist, tone } from './format.js';
import { icon } from './icons.js';
import { filesOf, itemOf } from './library.js';
import { byId, closeMenu, isMenuOpen, menuFrom, say, setIcon } from './pieces.js';
import { keepFrame, pictureOf } from './posters.js';
import { languageOf, parseCues, subtitlesFor } from './subtitles.js';

const IDLE_MILLIS = 2600;
const WAIT_MILLIS = 700;
const WATCH_MILLIS = 250;
const SKIP_SECONDS = 10;
const STEP_SECONDS = 5;
const SAVE_EVERY = 5;
const FINISHED_PART = 0.96;
const POSTER_AFTER = 12;
const MAX_SUBTITLE_BYTES = 4_000_000;
const SPEEDS = [0.5, 0.75, 1, 1.25, 1.5, 2];
const MIN_WINDOW = { width: 480, height: 360 };

const video = byId('video');
const stage = byId('player');
const track = byId('track');
const deck = byId('deck');

let now = null;
let idleTimer = 0;
let waitTimer = 0;
let savedAt = 0;
let sizeBefore = null;
let fullscreen = false;
let left = () => {};

export const current = () => now;
export const isOpen = () => !stage.hidden;
export const playing = () => now?.item ?? null;
export function onLeave(handler) { left = handler; }

const placeKey = (item, file) => `at:${item.objectId}/${file.index}`;

/* Factory from a file's kind to how the stage shows it */
const SHOW = {
  video: () => { video.hidden = false; byId('cover').hidden = true; },
  audio: (item) => {
    const cover = byId('cover');
    const picture = pictureOf(item);
    video.hidden = false;
    cover.hidden = false;
    cover.style.setProperty('--tone', tone(item.objectId));
    cover.style.backgroundImage = picture ? `url("${picture}")` : '';
    cover.innerHTML = picture ? '' : icon('audio');
  },
  image: (item, file) => {
    const photo = byId('photo');
    video.hidden = true;
    byId('cover').hidden = true;
    photo.src = file.streamUrl;
    photo.alt = baseName(file.path);
  },
};

export function play(item, file) {
  if (!item || !file) return;
  savePlace();
  now = { item, file, cues: null, posterTaken: Boolean(pictureOf(item)) };
  stage.hidden = false;
  byId('library').inert = true;
  document.body.dataset.view = 'player';
  stage.className = file.kind;
  byId('stop').hidden = true;
  byId('photo').hidden = file.kind !== 'image';
  deck.classList.toggle('photo-only', file.kind === 'image');
  SHOW[file.kind]?.(item, file);
  byId('title').textContent = item.fileCount > 1 ? baseName(file.path) : item.name;
  dropCues();
  if (file.kind === 'image') {
    stopMedia();
  } else {
    video.crossOrigin = 'anonymous';
    video.src = file.streamUrl;
    video.play().catch(() => {});
    waiting();
    startSubtitles();
  }
  paintButtons();
  paintTime();
  announce();
  stir();
}

function stopMedia() {
  video.pause();
  video.removeAttribute('src');
  video.load();
  clearTimeout(waitTimer);
  byId('wait').hidden = true;
}

export async function leave() {
  if (!isOpen()) return;
  savePlace();
  stopMedia();
  byId('photo').removeAttribute('src');
  closeMenu();
  stage.hidden = true;
  byId('library').inert = false;
  document.body.dataset.view = 'library';
  document.body.classList.remove('still');
  byId('title').textContent = 'PUDN';
  clearTimeout(idleTimer);
  if ('mediaSession' in navigator) navigator.mediaSession.metadata = null;
  if (fullscreen) await setFullscreen(false);
  else restoreWindow();
  const last = now;
  now = null;
  left(last);
}

/* The window takes the shape of the video, and gets its own size back afterwards */

function fitWindow() {
  if (fullscreen || !video.videoWidth || now?.file.kind !== 'video') return;
  if (outerWidth >= screen.availWidth - 4) return;
  const ratio = video.videoWidth / video.videoHeight;
  sizeBefore ??= { width: innerWidth, height: innerHeight };
  let width = Math.max(MIN_WINDOW.width, innerWidth);
  let height = Math.round(width / ratio);
  const tallest = Math.round(screen.availHeight * 0.88);
  if (height > tallest) {
    height = tallest;
    width = Math.max(MIN_WINDOW.width, Math.round(height * ratio));
  }
  height = Math.max(MIN_WINDOW.height, height);
  sizeBefore.fitted = { width, height };
  frame.setSize(width, height).catch(() => {});
}

function restoreWindow() {
  if (!sizeBefore) return;
  const { width, height, fitted } = sizeBefore;
  sizeBefore = null;
  /* Someone who resized the window meant it */
  if (Math.abs(innerWidth - fitted.width) < 6 && Math.abs(innerHeight - fitted.height) < 40) frame.setSize(width, height).catch(() => {});
}

export async function setFullscreen(wanted) {
  await frame.setFullscreen(wanted).catch(() => {});
}

export function fullscreenChanged(value) {
  if (fullscreen === value) return;
  fullscreen = value;
  document.body.classList.toggle('no-lights', value);
  setIcon(byId('fullscreen'), value ? 'shrink' : 'expand', value ? 'Exit full screen' : 'Full screen');
  if (!value && !isOpen()) restoreWindow();
}

/* Places peers stopped at */

function savePlace() {
  if (!now || !Number.isFinite(video.duration) || video.duration < 60) return;
  const part = video.currentTime / video.duration;
  if (part > FINISHED_PART || video.currentTime < STEP_SECONDS) localStorage.removeItem(placeKey(now.item, now.file));
  else localStorage.setItem(placeKey(now.item, now.file), String(video.currentTime));
}

function returnToPlace() {
  const saved = Number(localStorage.getItem(placeKey(now.item, now.file)));
  if (saved > 0 && saved < video.duration) video.currentTime = saved;
}

/* Controls */

export function toggle() {
  if (!now || now.file.kind === 'image') return;
  if (video.paused) video.play().catch(() => {});
  else video.pause();
}

export function seekBy(seconds) {
  if (now && Number.isFinite(video.duration)) video.currentTime = Math.max(0, Math.min(video.duration - 0.1, video.currentTime + seconds));
  stir();
}

export function setVolume(value) {
  video.volume = Math.max(0, Math.min(1, value));
  video.muted = video.volume === 0;
  localStorage.setItem('volume', String(video.volume));
  stir();
}

export function step(by) {
  if (!now) return false;
  const list = playlist(filesOf(now.item.id));
  const wanted = list[list.findIndex((file) => file.index === now.file.index) + by];
  if (wanted) play(itemOf(now.item.id) ?? now.item, wanted);
  return Boolean(wanted);
}

function setSpeed(value) {
  video.playbackRate = value;
  video.defaultPlaybackRate = value;
  byId('speed').textContent = `${value}×`;
}

export function stepSpeed(by) {
  const wanted = SPEEDS[SPEEDS.indexOf(video.playbackRate) + by];
  if (wanted) setSpeed(wanted);
  stir();
}

function paintButtons() {
  const playing = !video.paused;
  setIcon(byId('toggle'), playing ? 'pause' : 'play', playing ? 'Pause' : 'Play');
  setIcon(byId('mute'), video.muted ? 'muted' : 'sound', video.muted ? 'Unmute' : 'Mute');
  const volume = byId('volume');
  volume.value = String(video.muted ? 0 : video.volume);
  volume.style.setProperty('--at', `${volume.value * 100}%`);
  if (!now) return;
  const list = playlist(filesOf(now.item.id));
  const at = list.findIndex((file) => file.index === now.file.index);
  byId('previous').hidden = list.length < 2;
  byId('next').hidden = list.length < 2;
  byId('previous').disabled = at <= 0;
  byId('next').disabled = at < 0 || at >= list.length - 1;
  const still = now.file.kind === 'image';
  for (const id of ['toggle', 'mute', 'volume', 'time', 'speed', 'track']) byId(id).hidden = still;
  byId('captions').hidden = still || subtitlesFor(now.file, filesOf(now.item.id)).length === 0;
  byId('pip').hidden = now.file.kind !== 'video' || !video.webkitSupportsPresentationMode?.('picture-in-picture');
}

function paintTime() {
  const total = Number.isFinite(video.duration) ? video.duration : 0;
  byId('time').textContent = `${clock(video.currentTime)} / ${clock(total)}`;
  byId('played').style.transform = `scaleX(${total > 0 ? video.currentTime / total : 0})`;
  track.setAttribute('aria-valuemax', String(Math.floor(total)));
  track.setAttribute('aria-valuenow', String(Math.floor(video.currentTime)));
  track.setAttribute('aria-valuetext', `${clock(video.currentTime)} of ${clock(total)}`);
}

function paintLoaded() {
  if (!Number.isFinite(video.duration) || !now) return;
  const parts = ['transparent 0'];
  const whole = now.file.length > 0 && now.file.doneBytes >= now.file.length;
  for (let at = 0; at < video.buffered.length && !whole; at += 1) {
    const from = (video.buffered.start(at) / video.duration) * 100;
    const to = (video.buffered.end(at) / video.duration) * 100;
    parts.push(`transparent ${from}%`, `rgb(255 255 255 / .34) ${from}%`, `rgb(255 255 255 / .34) ${to}%`, `transparent ${to}%`);
  }
  byId('loaded').style.background = whole ? 'none' : `linear-gradient(90deg, ${parts.join(', ')})`;
}

/* What the download is doing while someone watches it */
export function itemsChanged(items) {
  if (!now) return;
  const item = items.find((other) => other.id === now.item.id);
  if (!item) {
    leave();
    return;
  }
  now.item = item;
  now.file = filesOf(item.id).find((file) => file.index === now.file.index) ?? now.file;
  const done = now.file.doneBytes >= now.file.length;
  byId('flow').textContent = done ? '' : item.peers > 0 ? `${bytes(item.downloadRate)}/s from ${peers(item.peers)}` : 'Waiting for peers';
  byId('wait-text').textContent = done ? '' : item.peers > 0 ? `Getting this part, ${bytes(item.downloadRate)}/s` : 'Waiting for peers';
  paintLoaded();
}

function waiting() {
  clearTimeout(waitTimer);
  waitTimer = setTimeout(() => { byId('wait').hidden = false; }, WAIT_MILLIS);
}

function flowing() {
  clearTimeout(waitTimer);
  byId('wait').hidden = true;
}

/* A video that plays and does not move is waiting, whatever was announced: with peers slower than
   the video, the picture is held until enough is here, and no event tells of it. */
const seen = { time: 0, at: 0 };
function watchPicture() {
  const moves = video.currentTime !== seen.time;
  if (moves || !now || video.paused || video.ended) Object.assign(seen, { time: video.currentTime, at: performance.now() });
  if (!now || video.paused) return;
  if (moves || video.ended) flowing();
  else if (byId('stop').hidden && performance.now() - seen.at > WAIT_MILLIS) byId('wait').hidden = false;
}

function stopped() {
  if (!now || !video.getAttribute('src')) return;
  flowing();
  const done = now.file.doneBytes >= now.file.length;
  const unreadable = video.error?.code === MediaError.MEDIA_ERR_SRC_NOT_SUPPORTED || video.error?.code === MediaError.MEDIA_ERR_DECODE;
  const { item, file } = now;
  byId('stop').hidden = false;
  byId('stop-title').textContent = unreadable ? 'PUDN can’t play this format' : 'Playback stopped';
  byId('stop-text').textContent = !unreadable ? 'The connection to the file was lost.' : done ? 'Another player on this computer may be able to.' : 'You can open it in another player when the download is done.';
  const action = byId('stop-action');
  action.hidden = unreadable && !done;
  action.textContent = unreadable ? 'Open in another player' : 'Try again';
  action.onclick = () => (unreadable ? call('openFile', { id: item.id, index: file.index }).catch((problem) => say(reasonOf(problem), true)) : play(item, file));
}

/* Subtitles */

/* One empty line stays under the words, so they never touch the edge */
function raised({ start, end, text }) {
  const cue = new VTTCue(start, end, text);
  cue.line = -(text.split('\n').length + 1);
  return cue;
}

function cueTrack() {
  now.cues ??= video.addTextTrack('subtitles', 'PUDN');
  return now.cues;
}

function dropCues() {
  for (const old of video.textTracks) {
    old.mode = 'disabled';
    for (const cue of [...(old.cues ?? [])]) old.removeCue(cue);
  }
}

async function useSubtitle(file) {
  dropCues();
  now.subtitle = file?.index ?? null;
  byId('captions').classList.toggle('on', Boolean(file));
  if (!file) return;
  if (file.length > MAX_SUBTITLE_BYTES) {
    say('That subtitle file is too large.', true);
    return;
  }
  const playing = now;
  try {
    const reply = await fetch(file.streamUrl);
    if (!reply.ok) throw new Error('unavailable');
    const cues = parseCues(new TextDecoder().decode(await reply.arrayBuffer()));
    if (now !== playing || now.subtitle !== file.index) return;
    if (cues.length === 0) throw new Error('empty');
    const target = cueTrack();
    target.mode = 'showing';
    for (const words of cues) target.addCue(raised(words));
  } catch {
    if (now !== playing) return;
    byId('captions').classList.remove('on');
    now.subtitle = null;
    say('PUDN can’t read that subtitle file.', true);
  }
}

function startSubtitles() {
  byId('captions').classList.remove('on');
  if (localStorage.getItem('subtitles') !== 'on') return;
  const first = subtitlesFor(now.file, filesOf(now.item.id))[0];
  if (first) useSubtitle(first);
}

export function captionsMenu() {
  if (!now) return;
  const files = subtitlesFor(now.file, filesOf(now.item.id));
  if (files.length === 0) {
    say('This video has no subtitle files.');
    return;
  }
  const pick = (file) => () => {
    localStorage.setItem('subtitles', file ? 'on' : 'off');
    useSubtitle(file);
  };
  menuFrom(byId('captions'), [
    { label: 'Off', checked: now.subtitle == null, run: pick(null) },
    ...files.map((file) => ({ label: languageOf(file.path) || baseName(file.path), checked: now.subtitle === file.index, run: pick(file) })),
  ]);
}

/* Controls leave after a while without the pointer */

export function stir() {
  document.body.classList.remove('still');
  clearTimeout(idleTimer);
  if (!isOpen()) return;
  idleTimer = setTimeout(() => {
    const busy = video.paused || isMenuOpen() || track.classList.contains('held') || deck.matches(':hover') || now?.file.kind === 'audio';
    if (busy && now?.file.kind !== 'image') stir();
    else document.body.classList.add('still');
  }, IDLE_MILLIS);
}

/* The system's own media keys and panel */

function announce() {
  if (!('mediaSession' in navigator)) return;
  const picture = pictureOf(now.item);
  navigator.mediaSession.metadata = new MediaMetadata({ title: byId('title').textContent, album: now.item.name, artwork: picture ? [{ src: picture, type: 'image/jpeg' }] : [] });
  const handlers = { play: toggle, pause: toggle, previoustrack: () => step(-1), nexttrack: () => step(1), seekbackward: () => seekBy(-SKIP_SECONDS), seekforward: () => seekBy(SKIP_SECONDS) };
  for (const [name, handler] of Object.entries(handlers)) navigator.mediaSession.setActionHandler(name, handler);
}

/* Position */

function timeAt(event) {
  const box = track.getBoundingClientRect();
  return Math.max(0, Math.min(1, (event.clientX - box.left) / box.width)) * (Number.isFinite(video.duration) ? video.duration : 0);
}

function pointAt(event) {
  const label = byId('hover-time');
  const box = track.getBoundingClientRect();
  label.hidden = !Number.isFinite(video.duration);
  label.textContent = clock(timeAt(event));
  label.style.left = `${Math.max(24, Math.min(box.width - 24, event.clientX - box.left))}px`;
}

track.addEventListener('pointerdown', (event) => {
  if (!Number.isFinite(video.duration)) return;
  track.setPointerCapture(event.pointerId);
  track.classList.add('held');
  video.currentTime = timeAt(event);
});
track.addEventListener('pointermove', (event) => {
  pointAt(event);
  if (track.classList.contains('held')) video.currentTime = timeAt(event);
});
for (const name of ['pointerup', 'pointercancel']) track.addEventListener(name, () => track.classList.remove('held'));
track.addEventListener('pointerleave', () => { byId('hover-time').hidden = true; });

export function setUp() {
  setIcon(byId('previous'), 'previous');
  setIcon(byId('next'), 'next');
  setIcon(byId('captions'), 'captions');
  setIcon(byId('pip'), 'pip');
  setIcon(byId('fullscreen'), 'expand');
  video.volume = Number(localStorage.getItem('volume') ?? 1);
  paintButtons();
  byId('toggle').addEventListener('click', toggle);
  byId('previous').addEventListener('click', () => step(-1));
  byId('next').addEventListener('click', () => step(1));
  byId('mute').addEventListener('click', () => { video.muted = !video.muted; });
  byId('volume').addEventListener('input', (event) => setVolume(Number(event.target.value)));
  byId('captions').addEventListener('click', captionsMenu);
  byId('fullscreen').addEventListener('click', () => setFullscreen(!fullscreen));
  byId('pip').addEventListener('click', () => video.webkitSetPresentationMode(video.webkitPresentationMode === 'picture-in-picture' ? 'inline' : 'picture-in-picture'));
  byId('speed').addEventListener('click', () => menuFrom(byId('speed'), SPEEDS.map((value) => ({ label: `${value}×`, checked: video.playbackRate === value, run: () => setSpeed(value) }))));
  let clicks = 0;
  stage.addEventListener('click', (event) => {
    if (event.target.closest('#deck, #stop')) return;
    clearTimeout(clicks);
    if (event.detail === 2) setFullscreen(!fullscreen);
    else clicks = setTimeout(toggle, 220);
  });
  addEventListener('pointermove', stir);
  for (const name of ['play', 'pause', 'volumechange']) video.addEventListener(name, () => { paintButtons(); stir(); });
  for (const name of ['waiting', 'stalled']) video.addEventListener(name, () => { if (video.readyState < 3) waiting(); });
  for (const name of ['canplay', 'seeked']) video.addEventListener(name, () => { if (video.paused) flowing(); });
  setInterval(watchPicture, WATCH_MILLIS);
  video.addEventListener('error', stopped);
  video.addEventListener('progress', paintLoaded);
  video.addEventListener('loadedmetadata', () => { returnToPlace(); fitWindow(); paintTime(); });
  video.addEventListener('ended', () => { savePlace(); if (!step(1)) stir(); });
  video.addEventListener('timeupdate', () => {
    if (!now) return;
    paintTime();
    if (Math.abs(video.currentTime - savedAt) > SAVE_EVERY) {
      savedAt = video.currentTime;
      savePlace();
    }
    if (!now.posterTaken && now.file.kind === 'video' && video.currentTime > POSTER_AFTER) now.posterTaken = keepFrame(now.item, video);
  });
}
