// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el } from '../parts/dom.js';
import { speed } from '../parts/format.js';
import { legend } from '../parts/legend.js';
import { Picture, ticks } from '../parts/picture.js';

const LEAST_SPAN_MS = 30_000;
const MOST_SPAN_MS = 120_000;
const HEIGHT = 220;
const EDGE = { left: 72, right: 14, top: 12, bottom: 24 };
const LINES = [{ meter: 'down', title: 'Download' }, { meter: 'up', title: 'Upload' }];

/** Download and upload over the last two minutes. */
export class Speed {
  #series = [];
  #frame = { from: 0, plot: 1, span: LEAST_SPAN_MS };
  #last = null;
  #picture = new Picture('Speed over the last two minutes', {
    describe: (x) => this.#describe(x), onChange: () => this.#last && this.show(...this.#last)
  });

  constructor() { this.element = el('div', {}, legend(['line-down', 'Download'], ['line-up', 'Upload']), this.#picture.element); }

  #placeAt(x) {
    const { from, plot, span } = this.#frame;
    const points = this.#series[0] ?? [];
    const at = Math.round((from + (x - EDGE.left) / plot * span - (points[0]?.at ?? 0)) / 1000);
    return x < EDGE.left || at < 0 || at >= points.length ? -1 : at;
  }

  #describe(x) {
    const at = this.#placeAt(x);
    if (at < 0) return null;
    const ago = Math.round((this.#last[1] - this.#series[0][at].at) / 1000);
    return [ago < 1 ? 'Now' : `${ago} s ago`, ...LINES.map(({ title }, line) => `${title} ${speed(this.#series[line][at].rate)}`)];
  }

  show(work, now) {
    this.#last = [work, now];
    const { context, width, ink } = this.#picture.begin(HEIGHT);
    const plot = Math.max(1, width - EDGE.left - EDGE.right);
    const high = HEIGHT - EDGE.top - EDGE.bottom;
    const span = Math.min(MOST_SPAN_MS, Math.max(LEAST_SPAN_MS, now - work.began));
    const from = now - span;
    this.#frame = { from, plot, span };
    this.#series = LINES.map(({ meter }) => work[meter].series(Math.max(from, work.began), now - 1000));
    const { step, most } = ticks(Math.max(1000, ...this.#series.flat().map(({ rate }) => rate)));
    const xOf = (at) => EDGE.left + Math.max(0, (at - from) / span) * plot;
    const yOf = (rate) => EDGE.top + high * (1 - rate / most);

    context.lineWidth = 1;
    context.fillStyle = ink.soft;
    context.textAlign = 'right';
    for (let mark = 0; mark <= most; mark += step) {
      context.strokeStyle = ink.line;
      context.beginPath();
      context.moveTo(EDGE.left, Math.round(yOf(mark)) + 0.5);
      context.lineTo(EDGE.left + plot, Math.round(yOf(mark)) + 0.5);
      context.stroke();
      context.fillText(mark === 0 ? '0' : speed(mark), EDGE.left - 8, yOf(mark));
    }
    context.textAlign = 'center';
    const apart = span > 60_000 ? 30 : 10;
    for (let ago = apart; ago * 1000 < span; ago += apart) context.fillText(`${ago} s ago`, xOf(now - ago * 1000), HEIGHT - 9);

    this.#series.forEach((points, line) => {
      context.strokeStyle = ink[LINES[line].meter];
      context.lineWidth = 2;
      context.lineJoin = 'round';
      context.beginPath();
      for (const { at, rate } of points) context.lineTo(xOf(at), yOf(rate));
      context.stroke();
    });
    const place = this.#picture.pointer ? this.#placeAt(this.#picture.pointer.x) : -1;
    if (place < 0) return;
    const x = xOf(this.#series[0][place].at);
    context.lineWidth = 1;
    context.strokeStyle = ink.soft;
    context.beginPath();
    context.moveTo(x, EDGE.top);
    context.lineTo(x, EDGE.top + high);
    context.stroke();
  }
}
