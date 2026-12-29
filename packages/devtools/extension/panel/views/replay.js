// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from '../parts/dom.js';
import { delay } from '../parts/format.js';
import { mayMove } from '../parts/motion.js';

const LEAST_MS = 4500;
const MOST_MS = 9000;
const REST_MS = 1500;

/** How much time passes in the picture while one millisecond passes here. */
function paceOf(span) {
  if (span < LEAST_MS) return Math.max(span, 1) / LEAST_MS;
  return span > MOST_MS ? span / MOST_MS : 1;
}

function wordsFor(pace) {
  const times = pace < 1 ? 1 / pace : pace;
  if (times < 1.5) return 'at its own speed';
  return `${times < 10 ? times.toFixed(1) : Math.round(times).toLocaleString('en')} times ${pace < 1 ? 'slower' : 'faster'}`;
}

/**
 * Plays again what an object did, slowed down or sped up so it can be followed. Most pages are
 * whole before anyone looks, so a quiet object plays once by itself. What happens now goes first.
 */
export class Replay {
  #played = new WeakSet();
  #run = null;
  #work = null;
  #text = el('span', { role: 'status' });
  #button = el('button', { type: 'button', text: 'Play again', on: { click: () => this.#begin(this.#work) } });

  constructor() { this.element = el('p', { className: 'replay', hidden: true }, this.#button, this.#text); }

  #begin(work) {
    const { oldest, newest } = work.flows;
    const pace = paceOf(newest.at - oldest.at);
    this.#played.add(work);
    this.#run = { work, pace, from: oldest.at, to: newest.at, started: performance.now() };
  }

  /** The moment of the past to show, with its pace, or null to show what is now. */
  moment(work, now, flight) {
    this.#work = work;
    const { newest, oldest } = work.flows;
    const isQuiet = Boolean(newest) && now - newest.at > Math.max(flight, REST_MS);
    const mayPlay = isQuiet && mayMove();
    this.element.hidden = !mayPlay;
    if (this.#run && (!mayPlay || this.#run.work !== work)) {
      this.#played.delete(this.#run.work); /* It was cut short, and plays when its object is quiet again */
      this.#run = null;
    }
    if (!mayPlay) return null;
    if (!this.#played.has(work)) this.#begin(work);
    const run = this.#run;
    const time = run ? run.from + (performance.now() - run.started) * run.pace : Infinity;
    if (run && time > run.to + flight * run.pace) this.#run = null;
    const lasted = newest.at - oldest.at;
    const took = delay(lasted);
    write(this.#text, lasted < 1 ? 'All of this came at once' : this.#run ? `Replay of what happened in ${took}, ${wordsFor(run.pace)}` : `All of this happened in ${took}`);
    return this.#run && { time, pace: run.pace };
  }
}
