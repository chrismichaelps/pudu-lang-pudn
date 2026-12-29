// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el } from '../parts/dom.js';
import { speed } from '../parts/format.js';
import { legend } from '../parts/legend.js';
import { mayMove } from '../parts/motion.js';
import { Picture, ticks } from '../parts/picture.js';

const LEAST_SPAN_MS = 30_000;
const MOST_SPAN_MS = 120_000;
const STEP_MS = 500;
const HEIGHT = 240;
const EDGE = { left: 72, right: 18, top: 14, bottom: 24 };
const LINES = [{ meter: 'down', title: 'Download' }, { meter: 'up', title: 'Upload' }];
const FOLLOWS = 0.12;

/* Each point with its neighbours, because blocks come in bursts that are no change of speed. */
const smooth = (points) => points.map(({ at }, place) => {
  const near = points.slice(Math.max(0, place - 1), place + 2);
  return { at, rate: near.reduce((sum, { rate }) => sum + rate, 0) / near.length };
});

/** Download and upload over the last two minutes, moving with the time. */
export class Speed {
  #work = null;
  #now = 0;
  #most = 1000;
  #span = LEAST_SPAN_MS;
  #series = [[], []];
  #picture = new Picture('Speed over the last two minutes', (x) => this.#describe(x));

  constructor() { this.element = el('div', {}, legend(['line-down', 'Download'], ['line-up', 'Upload']), this.#picture.element); }

  get #plot() { return Math.max(1, this.#picture.width - EDGE.left - EDGE.right); }
  #xOf(at) { return EDGE.left + (1 - (this.#now - at) / this.#span) * this.#plot; }

  #placeAt(x) {
    const points = this.#series[0];
    const at = this.#now - (1 - (x - EDGE.left) / this.#plot) * this.#span;
    const place = points.length > 0 ? Math.round((at - points[0].at) / STEP_MS) : -1;
    return x >= EDGE.left && place < points.length ? place : -1;
  }

  #describe(x) {
    const place = this.#placeAt(x);
    if (place < 0) return null;
    const ago = Math.round((this.#now - this.#series[0][place].at) / 1000);
    return [ago < 1 ? 'Now' : `${ago} s ago`, ...LINES.map(({ title }, line) => `${title} ${speed(this.#series[line][place].rate)}`)];
  }

  show(work, now) {
    this.#picture.tell();
    if (!mayMove()) this.frame(work, now);
  }

  frame(work, now) {
    this.#now = now;
    this.#span = Math.min(MOST_SPAN_MS, Math.max(LEAST_SPAN_MS, now - work.began));
    const from = Math.max(now - this.#span - STEP_MS, work.began);
    this.#series = LINES.map(({ meter }) => smooth(work[meter].series(from, now - STEP_MS, STEP_MS)));
    const { step, most } = ticks(Math.max(1000, ...this.#series.flat().map(({ rate }) => rate * 1.05)));
    /* The scale glides to its new height, so a jump of the scale is not read as a jump of the speed */
    this.#most = work === this.#work && mayMove() ? this.#most + (most - this.#most) * FOLLOWS : most;
    this.#work = work;

    const { context, ink } = this.#picture.begin(HEIGHT);
    const yOf = (rate) => EDGE.top + (HEIGHT - EDGE.top - EDGE.bottom) * (1 - rate / this.#most);
    this.#drawGrid(context, ink, yOf, step);
    context.save();
    context.beginPath();
    context.rect(EDGE.left, 0, this.#plot + EDGE.right, HEIGHT);
    context.clip();
    LINES.forEach(({ meter }, line) => this.#drawLine(context, ink[meter], this.#series[line], yOf, now));
    context.restore();
    this.#drawPointer(context, ink);
  }

  #drawGrid(context, ink, yOf, step) {
    context.lineWidth = 1;
    context.strokeStyle = ink.line;
    context.fillStyle = ink.soft;
    context.textAlign = 'right';
    for (let mark = 0; yOf(mark) >= EDGE.top - 6; mark += step) {
      const y = Math.round(yOf(mark)) + 0.5;
      context.beginPath();
      context.moveTo(EDGE.left, y);
      context.lineTo(EDGE.left + this.#plot, y);
      context.stroke();
      context.fillText(mark === 0 ? '0' : speed(mark), EDGE.left - 8, y);
    }
    context.textAlign = 'center';
    const apart = this.#span > 60_000 ? 30 : 10;
    for (let ago = apart; ago * 1000 < this.#span; ago += apart) context.fillText(`${ago} s ago`, this.#xOf(this.#now - ago * 1000), HEIGHT - 9);
  }

  #drawLine(context, color, points, yOf, now) {
    if (points.length < 2) return;
    const path = new Path2D();
    path.moveTo(this.#xOf(points[0].at), yOf(points[0].rate));
    for (let at = 1; at < points.length; at++) {
      const [before, point] = [points[at - 1], points[at]];
      const middle = (this.#xOf(before.at) + this.#xOf(point.at)) / 2;
      path.bezierCurveTo(middle, yOf(before.rate), middle, yOf(point.rate), this.#xOf(point.at), yOf(point.rate));
    }
    const last = points.at(-1);
    const [x, y] = [this.#xOf(last.at), yOf(last.rate)];
    const area = new Path2D(path);
    area.lineTo(x, yOf(0));
    area.lineTo(this.#xOf(points[0].at), yOf(0));
    const fade = context.createLinearGradient(0, EDGE.top, 0, yOf(0));
    fade.addColorStop(0, `color-mix(in srgb, ${color} 30%, transparent)`);
    fade.addColorStop(1, `color-mix(in srgb, ${color} 2%, transparent)`);
    context.fillStyle = fade;
    context.fill(area);
    context.strokeStyle = color;
    context.lineWidth = 2;
    context.lineJoin = 'round';
    context.stroke(path);
    if (last.rate < 1) return;
    const beat = now % 1400 / 1400;
    context.fillStyle = color;
    if (mayMove()) {
      context.globalAlpha = 0.35 * (1 - beat);
      context.beginPath();
      context.arc(x, y, 4 + 10 * beat, 0, 2 * Math.PI);
      context.fill();
      context.globalAlpha = 1;
    }
    context.beginPath();
    context.arc(x, y, 4, 0, 2 * Math.PI);
    context.fill();
  }

  #drawPointer(context, ink) {
    const place = this.#picture.pointer ? this.#placeAt(this.#picture.pointer.x) : -1;
    if (place < 0) return;
    const x = this.#xOf(this.#series[0][place].at);
    context.lineWidth = 1;
    context.strokeStyle = ink.soft;
    context.beginPath();
    context.moveTo(x, EDGE.top);
    context.lineTo(x, HEIGHT - EDGE.bottom);
    context.stroke();
  }
}
