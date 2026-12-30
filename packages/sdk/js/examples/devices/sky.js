// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The devices that are here, each a button that takes what is sent and shows how far it is.

import { createIcon, createRing } from './icons.js';
import { element, isOver, make, say, sentWords, share } from './words.js';

const OVER_MS = 6000;

class Tile {
  constructor(device, onPick) {
    this.device = device;
    this.meeting = null;
    const { ring, turn } = createRing();
    this.turn = turn;
    this.words = make('span', { className: 'quiet' });
    this.title = make('strong');
    this.mark = make('span', { className: 'mark' });
    this.icon = make('span', { className: 'icon' }, ring);
    this.button = make('button', { className: 'device', type: 'button' }, this.icon, this.title, this.mark, this.words);
    this.button.onclick = () => onPick(this.device);
    this.button.ondragover = (event) => { event.preventDefault(); this.button.classList.add('over'); };
    this.button.ondragleave = () => this.button.classList.remove('over');
    this.button.ondrop = (event) => {
      event.preventDefault();
      this.button.classList.remove('over');
      if (event.dataTransfer.files.length > 0) onPick(this.device, [...event.dataTransfer.files]);
    };
    this.row = make('li', {}, this.button);
    this.update(device);
  }

  get isBusy() { return this.meeting !== null && !isOver(this.meeting.guests[0]) && !['closed', 'expired', 'failed'].includes(this.meeting.state); }

  /** With its mark when another one is called the same. */
  get name() { return [this.title.textContent, this.device.mark].filter(Boolean).join(' '); }

  update(device) {
    this.device = device;
    this.title.textContent = device.name || 'A device';
    this.mark.textContent = device.mark;
    this.mark.hidden = !device.mark;
    this.icon.querySelector('svg:not(.ring)')?.remove();
    this.icon.prepend(createIcon(device.device));
    this.draw();
  }

  draw() {
    const guest = this.meeting?.guests[0];
    const words = this.meeting ? sentWords(guest) : '';
    this.words.textContent = words;
    this.turn(this.meeting ? share(guest) : 0);
    this.button.setAttribute('aria-label', `Send to ${this.name}${words ? `. ${words}` : ''}`);
  }

  /** Show how a sending goes, until a moment after its end. */
  follow(meeting, onOver) {
    this.meeting = meeting;
    this.draw();
    const watch = (guest) => {
      let state = '';
      const look = () => {
        if (this.meeting !== meeting) return;
        this.draw();
        if (guest.state === state) return;
        state = guest.state;
        if (state !== 'moving') say(`${this.name}: ${sentWords(guest)}`);
        if (isOver(guest)) setTimeout(() => { if (this.meeting === meeting) { this.meeting = null; this.draw(); onOver(); } }, OVER_MS);
      };
      guest.on('change', look);
      look();
    };
    if (meeting.guests[0]) watch(meeting.guests[0]);
    meeting.on('guest', watch);
  }
}

export class Sky {
  #tiles = new Map();
  #devices = [];
  #onPick;

  constructor(onPick) { this.#onPick = onPick; }

  /** Who left while something is still on its way to them stays until that is over. Urgent words are shown beside devices too. */
  show(devices, words, isUrgent = false) {
    this.#devices = devices;
    for (const device of devices) {
      if (!this.#tiles.has(device.id)) {
        this.#tiles.set(device.id, new Tile(device, this.#onPick));
        element('devices').append(this.#tiles.get(device.id).row);
      } else {
        this.#tiles.get(device.id).update(device);
      }
    }
    this.#sweep();
    element('empty').hidden = this.#tiles.size > 0 && !isUrgent;
    element('empty').textContent = words;
  }

  #sweep() {
    for (const [id, tile] of this.#tiles) {
      if (tile.isBusy || this.#devices.some((device) => device.id === id)) continue;
      tile.row.remove();
      this.#tiles.delete(id);
    }
  }

  follow(device, meeting) { this.#tiles.get(device.id)?.follow(meeting, () => this.#sweep()); }
}
