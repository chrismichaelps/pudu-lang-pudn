// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { bytes, percent, speed } from '../parts/format.js';
import { el } from '../parts/dom.js';
import { legend } from '../parts/legend.js';
import { mayMove } from '../parts/motion.js';
import { Picture, ease, shorten } from '../parts/picture.js';
import { Replay } from './replay.js';
import { Speed } from './speed.js';

const FLIGHT_MS = 900;
const MOST_IN_FLIGHT = 300;
const MOST_NODES = 9;
const ROW = 40;
const LEAST_HEIGHT = 250;
const HUB = 46;
const EYE = new Path2D('M44 436V190C44 108 114 44 200 44C278 44 340 84 382 146Q408 184 382 222C340 284 278 324 200 324C184 324 172 322 160 318');

const LOOKS = {
  kept: { ink: 'down', reach: 1 }, spare: { ink: 'spare', reach: 1 }, forged: { ink: 'text', reach: 0.72 }, sent: { ink: 'up', reach: 1 }
};

/** The busiest parties one by one, and the others as one. Their order stays while they are the same. */
function nodesOf(parties, name) {
  const busiest = [...parties].sort((a, b) => b.meter.total - a.meter.total || a.number - b.number);
  const alone = busiest.slice(0, parties.length > MOST_NODES ? MOST_NODES - 1 : MOST_NODES).sort((a, b) => a.number - b.number);
  const nodes = alone.map((party) => ({ parties: [party], name: name(party) }));
  const others = busiest.slice(alone.length);
  return others.length > 0 ? [...nodes, { parties: others, name: `${others.length} more` }] : nodes;
}

/** What had come and gone by a moment of the past: bytes for each party, and how much of the object was here. */
function sumsAt({ flows, hereBytes, size }, { time }) {
  const sums = new Map();
  let [kept, later] = [0, 0];
  for (const { at, source, caller, bytes: length, result } of flows.between(-Infinity, Infinity, Infinity)) {
    if (result === 'kept') [kept, later] = at <= time ? [kept + length, later] : [kept, later + length];
    const key = result === 'sent' ? `out ${caller}` : `in ${source}`;
    if (at <= time) sums.set(key, (sums.get(key) ?? 0) + length);
  }
  const before = Math.max(0, hereBytes - kept - later);
  return { of: ({ parties, isSource }) => parties.reduce((sum, { number }) => sum + (sums.get(`${isSource ? 'in' : 'out'} ${number}`) ?? 0), 0), progress: size > 0 ? Math.min(1, (before + kept) / size) : 1 };
}

const isUp = (party) => party.state === 'connected' || party.left === false;
const hostOf = (address) => (URL.canParse(address) && new URL(address).host) || address;

/** Which computer it is. The whole address is in the Peers tab. */
const nameSource = ({ kind, address }) => (kind === 'relay' ? `Relay ${hostOf(address)}` : hostOf(address));

/** The blocks of the last moment on their way, in from the sources and out to those who take them, and their speed. */
export class Flow {
  #work = null;
  #now = 0;
  #places = [];
  #speed = new Speed();
  #replay = new Replay();
  #picture = new Picture('Blocks moving between this end and its peers. The Peers tab holds the same as a table.', (x, y) => this.#describe(x, y));

  constructor() {
    this.element = el('div', { className: 'flow' },
      legend(['mark-here', 'Kept'], ['mark-spare', 'Came second'], ['mark-forged', 'False, refused'], ['mark-wait', 'Sent']), this.#picture.element, this.#replay.element,
      el('h2', { text: 'Speed' }), this.#speed.element);
  }

  #describe(x, y) {
    const place = this.#places.find((each) => Math.hypot(each.x - x, each.y - y) < 18 || (Math.abs(each.y - y) < 14 && (each.isSource ? x < each.x : x > each.x)));
    if (!place) return null;
    const { name, parties, isSource } = place;
    const total = parties.reduce((sum, { meter }) => sum + meter.total, 0);
    const rate = parties.reduce((sum, { meter }) => sum + meter.rate(this.#now), 0);
    return [name, `${isSource ? 'Received' : 'Sent'} ${bytes(total)}`, `Now ${speed(rate)}`, ...(parties[0].reason && parties.length === 1 ? [parties[0].reason] : [])];
  }

  show(work, now) {
    this.#work = work;
    this.#now = now;
    this.#picture.tell();
    this.#speed.show(work, now);
    if (!mayMove()) this.#draw(work, now);
  }

  frame(work, now) {
    this.#draw(work, now);
    this.#speed.frame(work, now);
  }

  #draw(work, now) {
    const past = this.#replay.moment(work, now, FLIGHT_MS);
    const sums = past && sumsAt(work, past);
    const sources = nodesOf([...work.sources.values()], nameSource);
    const takers = nodesOf([...work.callers.values()].filter(({ left }) => !left), ({ number }) => `Peer ${number}`);
    const height = Math.max(LEAST_HEIGHT, Math.max(sources.length, takers.length) * ROW + 40);
    const { context, width, ink } = this.#picture.begin(height);
    if (width === 0) return;
    const hub = { x: takers.length > 0 ? width / 2 : width * 0.64, y: height / 2 };
    const edge = Math.min(190, width * 0.3);
    const lay = (nodes, isSource) => nodes.map((node, at) => ({
      ...node, isSource, x: isSource ? edge : width - edge, y: height / 2 + (at - (nodes.length - 1) / 2) * ROW
    }));
    this.#places = [...lay(sources, true), ...lay(takers, false)];
    const routes = new Map();
    for (const place of this.#places) {
      const route = this.#route(place, hub);
      for (const { number } of place.parties) routes.set(`${place.isSource ? 'in' : 'out'} ${number}`, route);
      this.#drawRoute(context, ink, place, route, now);
    }
    if (mayMove()) this.#drawBlocks(context, ink, work, routes, past ?? { time: now, pace: 1 });
    for (const place of this.#places) this.#drawNode(context, ink, place, now, sums);
    this.#drawHub(context, ink, hub, work, now, sums);
  }

  #route({ x, y, isSource }, hub) {
    const side = isSource ? -1 : 1;
    const end = { x: hub.x + side * HUB, y: hub.y + (y - hub.y) * 0.12 };
    const bend = Math.abs(end.x - x) * 0.55;
    return [{ x, y }, { x: x - side * bend, y }, { x: end.x + side * bend, y: end.y }, end];
  }

  #drawRoute(context, ink, { parties, isSource }, [a, b, c, d], now) {
    const rate = parties.reduce((sum, { meter }) => sum + meter.rate(now), 0);
    const isOpen = parties.some(isUp);
    context.strokeStyle = rate > 0 ? ink[isSource ? 'down' : 'up'] : ink['line-strong'];
    context.globalAlpha = rate > 0 ? 0.22 : isOpen ? 0.7 : 0.4;
    context.lineWidth = rate > 0 ? Math.min(12, 1.5 + Math.log10(1 + rate / 10000) * 3) : 1.5;
    context.setLineDash(isOpen ? [] : [3, 5]);
    context.beginPath();
    context.moveTo(a.x, a.y);
    context.bezierCurveTo(b.x, b.y, c.x, c.y, d.x, d.y);
    context.stroke();
    context.setLineDash([]);
    context.globalAlpha = 1;
  }

  /* A block flies for a moment that ends when it was checked, or begins when it was sent. */
  #drawBlocks(context, ink, work, routes, { time, pace }) {
    const flight = FLIGHT_MS * pace;
    for (const { at, source, caller, bytes: size, result } of work.flows.between(time - flight, time, MOST_IN_FLIGHT)) {
      const route = routes.get(result === 'sent' ? `out ${caller}` : `in ${source}`);
      const look = LOOKS[result];
      if (!route || !look) continue;
      const part = (time - at) / flight;
      const along = ease(part) * look.reach;
      const t = result === 'sent' ? 1 - along : along;
      const radius = Math.min(5.5, 3 + Math.log2(1 + size / 16384) * 0.7);
      context.fillStyle = ink[look.ink];
      for (let tail = 3; tail >= 0; tail--) {
        const back = Math.min(1, Math.max(0, t + (result === 'sent' ? 1 : -1) * tail * 0.022));
        const [x, y] = this.#along(route, back);
        context.globalAlpha = (tail === 0 ? 1 : 0.22 - tail * 0.05) * Math.min(1, (1 - part) * 5);
        context.beginPath();
        context.arc(x, y, radius * (1 - tail * 0.14), 0, 2 * Math.PI);
        context.fill();
      }
    }
    context.globalAlpha = 1;
  }

  #along([a, b, c, d], t) {
    const s = 1 - t;
    const mix = (axis) => s * s * s * a[axis] + 3 * s * s * t * b[axis] + 3 * s * t * t * c[axis] + t * t * t * d[axis];
    return [mix('x'), mix('y')];
  }

  #drawNode(context, ink, place, now, sums) {
    const { parties, name, x, y, isSource } = place;
    const rate = parties.reduce((sum, { meter }) => sum + meter.rate(now), 0);
    const isRefused = parties.every(({ state }) => state === 'refused');
    const color = rate > 0 ? ink[isSource ? 'down' : 'up'] : parties.some(isUp) ? ink.good : ink['line-strong'];
    context.fillStyle = ink.bg;
    context.strokeStyle = isRefused ? ink.text : color;
    context.lineWidth = 2;
    context.beginPath();
    context.arc(x, y, 7, 0, 2 * Math.PI);
    context.fill();
    context.stroke();
    if (isRefused) {
      context.beginPath();
      context.moveTo(x - 5, y + 5);
      context.lineTo(x + 5, y - 5);
      context.stroke();
    } else if (parties.some(isUp)) {
      context.fillStyle = color;
      context.beginPath();
      context.arc(x, y, 3, 0, 2 * Math.PI);
      context.fill();
    }
    const at = x + (isSource ? -16 : 16);
    context.textAlign = isSource ? 'right' : 'left';
    context.fillStyle = ink.text;
    context.fillText(shorten(name, Math.max(8, Math.floor((Math.min(190, this.#picture.width * 0.3) - 18) / 6.2))), at, y - 6);
    context.fillStyle = ink.soft;
    context.fillText(isRefused ? 'refused' : sums ? bytes(sums.of(place)) : rate > 0 ? speed(rate) : parties.some(isUp) ? 'quiet' : 'not connected', at, y + 8);
  }

  #drawHub(context, ink, { x, y }, work, now, sums) {
    const progress = sums?.progress ?? work.progress;
    const radius = HUB - 8;
    context.fillStyle = ink.bg;
    context.beginPath();
    context.arc(x, y, HUB, 0, 2 * Math.PI);
    context.fill();
    context.lineWidth = 5;
    context.strokeStyle = ink.missing;
    context.beginPath();
    context.arc(x, y, radius, 0, 2 * Math.PI);
    context.stroke();
    context.strokeStyle = ink.down;
    context.lineCap = 'round';
    context.beginPath();
    context.arc(x, y, radius, -Math.PI / 2, -Math.PI / 2 + 2 * Math.PI * Math.min(1, progress));
    if (progress > 0) context.stroke();
    context.save();
    context.translate(x - 15, y - 17);
    context.scale(0.072, 0.072);
    context.lineWidth = 72;
    context.stroke(EYE);
    context.fillStyle = ink.down;
    context.beginPath();
    context.arc(212, 184, 54, 0, 2 * Math.PI);
    context.fill();
    context.restore();
    context.lineCap = 'butt';
    context.textAlign = 'center';
    context.fillStyle = ink.heading;
    context.font = '600 13px system-ui, sans-serif';
    context.fillText(work.isReady ? percent(progress) : 'Finding it', x, y + HUB + 14);
    context.font = '11px system-ui, sans-serif';
    context.fillStyle = ink.soft;
    const [down, up] = [work.down.rate(now), work.up.rate(now)];
    const text = [down > 0 && `in ${speed(down)}`, up > 0 && `out ${speed(up)}`].filter(Boolean).join(', ');
    context.fillText(sums ? 'as it was' : text || (work.isWhole ? 'everything is here' : ''), x, y + HUB + 31);
  }
}
