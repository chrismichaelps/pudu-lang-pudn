/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The developer tools: the same panel a browser shows, here in a frame of its own over the library or the player. */

import { call, listen } from './bridge.js';
import { byId } from './pieces.js';

const PANEL = 'tools/panel/index.html?in=app';
const stage = byId('tools');
let left = () => {};
let picked = () => {};

export const isOpen = () => !stage.hidden;
export const onLeave = (handler) => { left = handler; };

/* All the panel may ask of the app */
const host = {
  wanted: '',
  read: (since, epoch) => call('activity', { since, epoch }),
  save: (text) => call('saveRecording', { text }),
  async pick() {
    picked('');
    const answer = new Promise((resolve) => { picked = resolve; });
    await call('choose', { dialog: 'recording' });
    return answer;
  },
  leave: () => leave(),
};

listen('recording', (text) => picked(text));

/* A frame that is not there asks for nothing, so closed tools cost nothing */
export function open(root = '') {
  host.wanted = root;
  window.pudnTools = host;
  const frame = document.createElement('iframe');
  frame.title = 'Developer tools';
  frame.src = PANEL;
  frame.addEventListener('load', () => frame.contentWindow?.focus());
  stage.replaceChildren(frame);
  stage.hidden = false;
  document.body.classList.add('tools');
  byId('library').inert = byId('player').inert = true;
}

export function leave() {
  if (!isOpen()) return;
  picked('');
  stage.hidden = true;
  stage.replaceChildren();
  document.body.classList.remove('tools');
  byId('player').inert = false;
  byId('library').inert = !byId('player').hidden;
  left();
}
