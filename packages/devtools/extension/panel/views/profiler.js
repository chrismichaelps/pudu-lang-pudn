// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el, write } from '../parts/dom.js';
import { bytes, count, delay } from '../parts/format.js';
import { legend } from '../parts/legend.js';
import { mayMove } from '../parts/motion.js';
import { Picture, shorten, ticks } from '../parts/picture.js';
import { Table } from '../parts/table.js';

const LINE = 5;
const LEAST_LINES = 4;
const MOST_LINES = 12;
const BETWEEN = 10;
const MOST_LANES = 16;
const READER = 24;
const NAMES = 150;
const TOP = 22;
const LEAST_SPAN = 5;
const FIRST_SPAN = 1000;
const SLOWEST = 12;

const RESULTS = {
  kept: { title: 'Kept', ink: 'down' }, spare: { title: 'Came second', ink: 'spare' }, forged: { title: 'False', ink: 'text' },
  failed: { title: 'No answer', ink: 'soft' }, open: { title: 'Under way', ink: 'asked' }
};

const middle = (values, part) => values.sort((a, b) => a - b)[Math.min(values.length - 1, Math.floor(values.length * part))] ?? null;

/** When every block was asked for and answered, one lane for each source. */
export class Profiler {
  #work = null;
  #now = 0;
  #from = 0;
  #held = null;
  #view = null;
  #lanes = [];
  #picture = new Picture('Requests over time', (x, y) => this.#describe(x, y));
  #hold = el('button', { type: 'button', text: 'Pause', on: { click: () => this.#toggle() } });
  #figures = el('dl', { className: 'figures' });
  #slowest = new Table('Slowest answers', [
    { title: 'Block', number: true, value: ({ index }) => count(index) },
    { title: 'Source', wide: true, value: ({ source }) => this.#nameOf(source) },
    { title: 'Took', number: true, value: ({ from, to }) => delay(to - from) },
    { title: 'Checking', number: true, value: ({ checking }) => delay(checking) },
    { title: 'Size', number: true, value: (request) => bytes(request.bytes) },
    { title: 'Result', value: ({ result }) => RESULTS[result].title }
  ], { empty: 'No answer in this time.' });
  #hint = el('p', { className: 'quiet' });
  #body = el('div', {},
    el('div', { className: 'tools' }, this.#hold,
      el('button', { type: 'button', text: 'Clear', title: 'Start from this moment', on: { click: () => this.#clear() } }),
      el('button', { type: 'button', text: 'Show all', title: 'Fit the whole time in the picture', on: { click: () => this.#fit() } }),
      legend(['mark-here', 'Kept'], ['mark-spare', 'Came second'], ['mark-forged', 'False'], ['mark-failed', 'No answer'], ['mark-asked', 'Under way'], ['mark-wait', 'Reader waits'])),
    this.#figures, this.#picture.element,
    this.#hint,
    el('h2', { text: 'Slowest answers' }), this.#slowest.element);
  #empty = el('p', { className: 'empty', text: 'Only a program that downloads by itself reports each request. This object has none.' });

  constructor() {
    this.element = el('div', { className: 'profiler' }, this.#empty, this.#body);
    const { surface } = this.#picture;
    surface.addEventListener('wheel', (event) => this.#zoom(event), { passive: false });
    surface.addEventListener('pointerdown', (event) => surface.setPointerCapture(event.pointerId));
    surface.addEventListener('pointermove', (event) => event.buttons === 1 && this.#drag(event));
  }

  #nameOf(number) {
    const source = this.#work.sources.get(number);
    return source ? source.address.replace(/^\w+:\/\//, '') : `Source ${number}`;
  }

  /* While nothing is under way the picture ends with the last thing that happened. */
  get #end() {
    const { requests, waits, openCount } = this.#work;
    const last = openCount > 0 ? this.#now : Math.max(0, ...requests.slice(-300).map(({ to }) => to ?? 0), waits.at(-1)?.to ?? 0);
    return Math.max(Math.min(this.#held ?? Infinity, last), this.#from + FIRST_SPAN);
  }

  get #range() { return this.#view ?? { from: this.#from, to: this.#end }; }

  #toggle() {
    this.#held = this.#held === null ? this.#now : null;
    write(this.#hold, this.#held === null ? 'Pause' : 'Go on');
    this.show(this.#work, this.#now);
  }

  #clear() {
    this.#from = this.#now;
    this.#fit();
  }

  #fit() {
    this.#view = null;
    this.show(this.#work, this.#now);
  }

  #timeAt(x) {
    const { from, to } = this.#range;
    return from + (x - NAMES) / Math.max(1, this.#picture.width - NAMES) * (to - from);
  }

  #zoom(event) {
    event.preventDefault();
    const { from, to } = this.#range;
    const at = this.#timeAt(Math.max(NAMES, event.offsetX));
    const times = Math.exp(Math.max(-1, Math.min(1, event.deltaY / 240)));
    if ((to - from) * times < LEAST_SPAN) return;
    const end = this.#end;
    const view = { from: Math.max(this.#from, at - (at - from) * times), to: Math.min(end, at + (to - at) * times) };
    this.#view = view.from <= this.#from && view.to >= end ? null : view;
    this.show(this.#work, this.#now);
  }

  #drag(event) {
    const { from, to } = this.#range;
    const by = -event.movementX / Math.max(1, this.#picture.width - NAMES) * (to - from);
    const end = this.#end;
    const moved = Math.max(this.#from - from, Math.min(end - to, by));
    this.#view = { from: from + moved, to: to + moved };
    this.show(this.#work, this.#now);
  }

  #describe(x, y) {
    if (x < NAMES) return null;
    const [at, near] = [this.#timeAt(x), Math.abs(this.#timeAt(x + 2) - this.#timeAt(x))];
    if (y >= TOP && y < TOP + READER) {
      const wait = this.#work.waits.findLast(({ from, to }) => from - near <= at && to + near >= at);
      return wait ? [`Reader waited ${delay(wait.to - wait.from)}`, `for block ${count(wait.index)}`] : null;
    }
    const lane = this.#lanes.find(({ top, lines }) => y >= top && y < top + lines * LINE);
    if (!lane) return null;
    const line = Math.floor((y - lane.top) / LINE);
    const request = this.#work.requestsIn(at - near, at + near).findLast(({ source, slot }) => source === lane.number && slot % lane.lines === line);
    if (!request) return null;
    return [
      `Block ${count(request.index)}, ${RESULTS[request.result].title.toLowerCase()}`, `Asked at ${delay(request.from - this.#from)}`,
      ...(request.to === null ? [] : [`Took ${delay(request.to - request.from)}, checking ${delay(request.checking)}`, bytes(request.bytes)])
    ];
  }

  #take(work, now) {
    if (work !== this.#work) {
      this.#work = work;
      this.#from = work.began;
      this.#view = null;
    }
    this.#now = now;
  }

  show(work, now) {
    this.#take(work, now);
    this.#empty.hidden = work.kind === 'download';
    this.#body.hidden = work.kind !== 'download';
    if (work.kind !== 'download') return;
    const { from, to } = this.#range;
    this.#sumUp(work.requestsIn(from, to), work.waits.filter((wait) => wait.from <= to && wait.to >= from), from, to);
    const left = work.sources.size - MOST_LANES;
    write(this.#hint, `Turn the wheel to look closer, and drag to move.${left > 0 ? ` The ${MOST_LANES} busiest sources are drawn, and ${left} more are counted.` : ''}`);
    this.#picture.tell();
    if (!mayMove()) this.frame(work, now);
  }

  frame(work, now) {
    this.#take(work, now);
    if (work.kind !== 'download' || this.#picture.width === 0) return;
    const { from, to } = this.#range;
    const busiest = [...work.sources.values()].sort((a, b) => b.answers - a.answers || a.number - b.number).slice(0, MOST_LANES).sort((a, b) => a.number - b.number);
    let top = TOP + READER;
    this.#lanes = busiest.map(({ number, slots }) => {
      const lane = { number, top, lines: Math.min(MOST_LINES, Math.max(LEAST_LINES, slots)) };
      top += lane.lines * LINE + BETWEEN;
      return lane;
    });
    const { context, width, height, ink } = this.#picture.begin(top);
    const plot = Math.max(1, width - NAMES);
    const xOf = (at) => NAMES + (at - from) / (to - from) * plot;
    this.#drawTimes(context, ink, xOf, plot, width, height, from, to);
    context.fillStyle = ink.text;
    context.fillText('Reader', 0, TOP + READER / 2 - 3);
    for (const { number, top: y, lines } of this.#lanes) context.fillText(shorten(this.#nameOf(number), 22), 0, y + lines * LINE / 2);
    context.save();
    context.beginPath();
    context.rect(NAMES, TOP, plot, height);
    context.clip();
    context.fillStyle = ink.up;
    for (const wait of work.waits) if (wait.to >= from && wait.from <= to) context.fillRect(xOf(wait.from), TOP + 3, Math.max(1, xOf(wait.to) - xOf(wait.from) - 1), 12);
    this.#drawRequests(context, ink, work.requestsIn(from, to), xOf);
    context.restore();
  }

  #drawTimes(context, ink, xOf, plot, width, height, from, to) {
    context.textAlign = 'left';
    context.strokeStyle = ink.line;
    context.fillStyle = ink.soft;
    context.lineWidth = 1;
    const { step } = ticks(to - from, Math.max(2, Math.floor(plot / 110)));
    for (let at = Math.ceil((from - this.#from) / step) * step; at <= to - this.#from; at += step) {
      const x = Math.round(xOf(at + this.#from)) + 0.5;
      context.beginPath();
      context.moveTo(x, TOP - 4);
      context.lineTo(x, height);
      context.stroke();
      if (x < width - 44) context.fillText(at === 0 ? '0' : delay(at), x + 4, 10);
    }
  }

  /* Bars that would lie on the same pixels are drawn once, so a long time costs no more than a short one. */
  #drawRequests(context, ink, requests, xOf) {
    const lanes = new Map(this.#lanes.map((lane) => [lane.number, { ...lane, ends: new Float64Array(lane.lines).fill(-1) }]));
    const colors = Object.fromEntries(Object.entries(RESULTS).map(([result, entry]) => [result, ink[entry.ink]]));
    const beat = mayMove() ? 0.75 + 0.25 * Math.sin(this.#now / 160) : 1;
    for (const { source, slot, from, to, result } of requests) {
      const lane = lanes.get(source);
      if (!lane || from > this.#now) continue;
      const line = slot % lane.lines;
      const x = xOf(from);
      const isOpen = to === null || to > this.#now;
      const end = Math.max(x + 1, xOf(isOpen ? this.#held ?? this.#now : to) - 1);
      if (end - lane.ends[line] < 0.7 && result === 'kept') continue;
      lane.ends[line] = end;
      context.globalAlpha = isOpen ? beat : 1;
      context.fillStyle = isOpen ? colors.open : colors[result];
      context.beginPath();
      if (end - x > 4) context.roundRect(x, lane.top + line * LINE, end - x, LINE - 1, 2);
      else context.rect(x, lane.top + line * LINE, end - x, LINE - 1);
      context.fill();
    }
    context.globalAlpha = 1;
  }

  #sumUp(requests, waits, from, to) {
    const answered = requests.filter(({ result }) => result !== 'open' && result !== 'failed');
    const times = answered.map((request) => request.to - request.from);
    const received = answered.reduce((sum, request) => sum + request.bytes, 0);
    const kept = answered.filter(({ result }) => result === 'kept').reduce((sum, request) => sum + request.bytes, 0);
    const checking = answered.reduce((sum, request) => sum + request.checking, 0);
    const figures = [
      ['Answers', count(answered.length)], ['Received', bytes(received)], ['Of use', received > 0 ? `${Math.floor(kept / received * 100)}%` : '\u2013'],
      ['Half within', delay(middle(times, 0.5))], ['95% within', delay(middle(times, 0.95))], ['Checking', answered.length ? delay(checking) : '\u2013'],
      ['Reader waited', waits.length ? delay(waits.reduce((sum, each) => sum + Math.min(to, each.to) - Math.max(from, each.from), 0)) : '\u2013']
    ];
    if (!this.#figures.firstChild) this.#figures.append(...figures.map(([title]) => el('div', {}, el('dt', { text: title }), el('dd'))));
    figures.forEach(([, value], at) => write(this.#figures.children[at].lastChild, value));
    this.#slowest.update([...answered].sort((a, b) => b.to - b.from - (a.to - a.from)).slice(0, SLOWEST), ({ source, index, from: began }) => `${source} ${index} ${began}`);
  }
}
