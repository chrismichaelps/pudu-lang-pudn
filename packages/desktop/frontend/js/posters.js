/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Pictures for rows: kept ones first, then one made from the item itself. */

import { call } from './bridge.js';
import { artworkFile, isDone } from './format.js';

const WIDTH = 1280;
const QUALITY = 0.82;
const MIN_LENGTH = 30000;
const GIVE_UP_MILLIS = 15000;
const RETRY_MILLIS = 20000;
const AT_ONCE = 3;                  /* Making a picture reads the file and draws, so few are made together */
const PICTURES_KEPT = 80;
const known = new Map();
const spare = new Map();             /* Of rows that are not on the page, the oldest first */
const waiting = [];
let running = 0;

export const pictureOf = (item) => (known.get(item.id)?.url || spare.get(item.id)) ?? '';

function jpegOf(source, width, height) {
  const canvas = document.createElement('canvas');
  const scale = Math.min(1, WIDTH / width);
  canvas.width = Math.round(width * scale);
  canvas.height = Math.round(height * scale);
  canvas.getContext('2d').drawImage(source, 0, 0, canvas.width, canvas.height);
  return canvas.toDataURL('image/jpeg', QUALITY);
}

function settled(element, wanted) {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error('timed out')), GIVE_UP_MILLIS);
    element.addEventListener(wanted, () => { clearTimeout(timer); resolve(); }, { once: true });
    element.addEventListener('error', () => { clearTimeout(timer); reject(new Error('unreadable')); }, { once: true });
  });
}

async function fromImage(url) {
  const image = new Image();
  image.crossOrigin = 'anonymous';
  image.src = url;
  await settled(image, 'load');
  return jpegOf(image, image.naturalWidth, image.naturalHeight);
}

async function fromVideo(url) {
  const video = document.createElement('video');
  video.crossOrigin = 'anonymous';
  video.muted = true;
  video.preload = 'auto';
  video.src = url;
  try {
    await settled(video, 'loadeddata');
    let best = '';
    /* A frame with little detail makes a tiny file: fades and title cards do */
    for (const part of [0.12, 0.35, 0.6]) {
      const arrived = settled(video, 'seeked');
      video.currentTime = (Number.isFinite(video.duration) ? video.duration : 10) * part;
      await arrived;
      const jpeg = jpegOf(video, video.videoWidth, video.videoHeight);
      if (jpeg.length > best.length) best = jpeg;
      if (best.length > MIN_LENGTH * 3) break;
    }
    return best;
  } finally {
    video.removeAttribute('src');
    video.load();
  }
}

export async function keep(item, url) {
  known.set(item.id, { url });
  await call('keepPoster', { id: item.id, jpeg: url.slice(url.indexOf(',') + 1) });
}

export function keepFrame(item, video) {
  if (pictureOf(item) || !video.videoWidth) return false;
  const jpeg = jpegOf(video, video.videoWidth, video.videoHeight);
  if (jpeg.length < MIN_LENGTH) return false;
  keep(item, jpeg).catch(() => {});
  return true;
}

/* The row left the page. Its picture stays for a while, and comes from the program again after that */
export function forget(item) {
  const url = known.get(item.id)?.url;
  if (!url) return;
  known.delete(item.id);
  spare.set(item.id, url);
  if (spare.size > PICTURES_KEPT) spare.delete(spare.keys().next().value);
}

function next() {
  while (running < AT_ONCE && waiting.length > 0) {
    running += 1;
    waiting.pop()().finally(() => {
      running -= 1;
      next();
    });
  }
}

/* Does nothing when the picture is here, on its way, or was looked for lately. The row asked for last comes first. */
export function find(item, files, changed, wanted) {
  if (spare.has(item.id)) {
    known.set(item.id, { url: spare.get(item.id) });
    spare.delete(item.id);
  }
  const entry = known.get(item.id);
  if (entry && (entry.url || entry.busy || Date.now() < entry.after)) return;
  known.set(item.id, { url: '', busy: true });
  waiting.push(async () => {
    if (wanted()) await look(item, files, changed);
    else known.delete(item.id);
    if (!wanted()) forget(item);
  });
  next();
}

async function look(item, files, changed) {
  try {
    const kept = await call('poster', { id: item.id });
    if (kept) {
      known.set(item.id, { url: kept });
      changed();
      return;
    }
    const art = artworkFile(files);
    const video = isDone(item) ? files.find((file) => file.kind === 'video' && file.doneBytes >= file.length) : null;
    const url = video ? await fromVideo(video.streamUrl) : art ? await fromImage(art.streamUrl) : '';
    if (url) {
      await keep(item, url);
      changed();
      return;
    }
  } catch {
    /* No picture is a normal state: the row keeps its colour */
  }
  known.set(item.id, { url: pictureOf(item), after: Date.now() + RETRY_MILLIS });
}
