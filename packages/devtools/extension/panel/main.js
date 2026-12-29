// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { createFeed } from './bridge/index.js';
import { createPlace } from './bridge/place.js';
import { readPolicy } from './bridge/policy.js';
import { redact } from './bridge/redact.js';
import { saveRecording } from './bridge/recording.js';
import { Ledger } from './model/ledger.js';
import { createStatus } from './model/status.js';
import { el, write } from './parts/dom.js';
import { bytes, count, percent, speed } from './parts/format.js';
import { BEHIND_MS, animate } from './parts/motion.js';
import { Table } from './parts/table.js';
import { createView, titleOf, viewKinds } from './views/index.js';

const DRAW_MS = 250;
const MANY = 8;
const NAMED = 6;
const PREPARE = { full: (whole) => whole, redacted: redact };
const element = (id) => document.getElementById(id);

/** Holds what is shown: a feed, what it reported, and what the reader chose. */
class Panel {
  #ledger = new Ledger();
  #feed = null;
  #isLive = true;
  #isMissing = false;
  #hasAnswer = false;
  #selected = null;
  #isChosen = false; /* Whether the reader picked the object, and not the panel */
  #kind = viewKinds[0];
  #views = new Map();
  #tabs = new Map();
  #now = 0;
  #shown = null;
  #table = new Table('Objects', [
    { title: 'Name', value: ({ name }) => name, by: ({ name }) => name.toLowerCase(), wide: true },
    { title: 'PUDN object', code: true, hint: 'The start of the root, the digest that names the object. The Overview has the whole name.', value: ({ root }) => root.slice(0, 10) || '\u2013', by: ({ root }) => root },
    { title: 'Size', number: true, value: ({ size, isReady }) => (isReady ? bytes(size) : '\u2013'), by: ({ size }) => size },
    { title: 'Here', number: true, fill: (cell, work) => this.#progress(cell, work), by: ({ progress }) => progress },
    { title: 'State', fill: (cell, work) => this.#status(cell, work), by: (work) => createStatus(work).name },
    { title: 'Down', number: true, value: ({ down }) => speed(down.rate(this.#now)), by: ({ down }) => down.rate(this.#now) },
    { title: 'Up', number: true, value: ({ up }) => speed(up.rate(this.#now)), by: ({ up }) => up.rate(this.#now) },
    { title: 'Sources', number: true, value: ({ connected, sources, info }) => `${count(connected)} of ${count(info?.peersKnown ?? sources.size)}` },
    { title: 'Takers', number: true, hint: 'Peers that take blocks from here', value: ({ listeners }) => count(listeners) }
  ], { onSelect: (id) => this.#select(id), empty: 'No object has this in its name or root.' });

  #place;
  #wanted;

  constructor(place) {
    this.#place = place;
    this.#wanted = place.wanted;
    element('works').append(this.#table.element);
    for (const kind of viewKinds) {
      const tab = el('button', { type: 'button', role: 'tab', id: `tab-${kind}`, text: titleOf(kind), 'aria-controls': 'view', on: { click: () => this.#turnTo(kind) } });
      this.#tabs.set(kind, tab);
      element('tabs').append(tab);
    }
    element('tabs').addEventListener('keydown', (event) => this.#step(event));
    element('reload').addEventListener('click', () => this.#place.way.reload());
    element('open').addEventListener('click', () => void this.#open());
    element('save').addEventListener('click', () => void this.#save('full'));
    element('save-redacted').addEventListener('click', () => void this.#save('redacted'));
    element('find').addEventListener('input', () => this.#draw());
    element('live').addEventListener('click', () => this.watch());
    this.#turnTo(this.#kind);
    setInterval(() => document.hidden || this.#draw(), DRAW_MS);
    animate(() => this.#shown && this.#views.get(this.#kind).frame?.(this.#shown, this.#clock()));
    addEventListener('resize', () => this.#draw());
  }

  /** Show only the ways to save that the policy leaves open. */
  obey({ full, redacted }) {
    element('save').hidden = !full;
    element('save-redacted').hidden = !redacted;
  }

  #clock() { return this.#ledger.clock(this.#isLive) - (this.#isLive ? BEHIND_MS : 0); }

  /** Follow what happens now. */
  watch() { this.follow('page', this.#place.way); }

  follow(kind, source) {
    const feed = createFeed(kind, source);
    this.#feed?.stop();
    this.#feed = feed;
    this.#isLive = kind === 'page';
    this.#ledger = new Ledger();
    element('live').hidden = this.#isLive;
    this.#complain('');
    feed.follow((batch, isNew) => {
      if (isNew) this.#ledger = new Ledger();
      this.#isMissing = false;
      this.#hasAnswer = true;
      this.#ledger.add(batch);
    }, () => {
      this.#isMissing = true;
      this.#hasAnswer = true;
      this.#ledger = new Ledger();
    });
    this.#draw();
  }

  #complain(text) {
    element('problem').hidden = text === '';
    element('problem').textContent = text;
  }

  async #open() {
    try {
      const text = await this.#place.pick();
      if (text) this.follow('recording', text);
    } catch (error) {
      this.#complain(error instanceof SyntaxError ? 'This file is not a PUDN recording.' : error.message);
    }
  }

  async #save(kind) {
    const policy = await readPolicy(); /* It may have changed since the panel opened */
    this.obey(policy);
    if (!policy[kind]) return;
    try {
      await this.#place.save(saveRecording(PREPARE[kind](await this.#feed.snapshot())));
    } catch (error) {
      this.#complain(`Nothing was saved. ${error.message}`);
    }
  }

  #progress(cell, work) {
    cell.style.setProperty('--part', work.progress);
    cell.classList.add('progress');
    write(cell, work.isReady ? percent(work.progress) : '\u2013');
  }

  #status(cell, work) {
    const { name, tone } = createStatus(work);
    cell.className = `state ${tone}`;
    write(cell, name);
  }

  #select(id) {
    this.#selected = id;
    this.#isChosen = true;
    this.#draw();
  }

  #step(event) {
    const by = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
    if (!by) return;
    const next = viewKinds[(viewKinds.indexOf(this.#kind) + by + viewKinds.length) % viewKinds.length];
    this.#turnTo(next);
    this.#tabs.get(next).focus();
  }

  #turnTo(kind) {
    this.#kind = kind;
    if (!this.#views.has(kind)) this.#views.set(kind, createView(kind));
    for (const [each, tab] of this.#tabs) {
      tab.setAttribute('aria-selected', String(each === kind));
      tab.tabIndex = each === kind ? 0 : -1;
    }
    element('view').setAttribute('aria-labelledby', `tab-${kind}`);
    element('view').replaceChildren(this.#views.get(kind).element);
    this.#draw();
  }

  /* Of a site it is known which files came as objects, and which the ordinary way. */
  #tellCover(cover) {
    const line = element('cover');
    line.hidden = !cover;
    if (!cover) return;
    const { files, plain } = cover;
    line.classList.toggle('is-whole', plain.length === 0);
    const named = plain.slice(0, NAMED).join(', ') + (plain.length > NAMED ? ` and ${count(plain.length - NAMED)} more` : '');
    write(line, plain.length === 0
      ? `All of this page is PUDN: ${files === 1 ? 'its one file is an object' : `its ${count(files)} files are objects`}, checked block by block.`
      : `${count(files - plain.length)} of the ${count(files)} files of this page are PUDN objects. Not from an object: ${named}.`);
  }

  /* Until the reader picks an object, the one that moves is shown, and it stays while it moves. With
     nothing moving the largest is, which has the most to tell. True when another one is shown. */
  #followMoving(works) {
    const { works: known } = this.#ledger;
    const current = known.get(this.#selected);
    if (!current) this.#isChosen = false;
    if (this.#isChosen) return false;
    const speedOf = ({ down, up }) => down.rate(this.#now) + up.rate(this.#now);
    if (current && speedOf(current) > 0) return false;
    const most = (measure) => works.reduce((best, work) => (measure(work) > measure(best) ? work : best));
    const busiest = most(speedOf);
    const next = speedOf(busiest) > 0 ? busiest : current ?? most(({ size }) => size);
    if (next === current) return false;
    this.#selected = next.id;
    return true;
  }

  #draw() {
    this.#now = this.#clock();
    const works = [...this.#ledger.works.values()];
    element('content').hidden = works.length === 0;
    element('nothing').hidden = works.length > 0 || !this.#hasAnswer;
    element('save').disabled = element('save-redacted').disabled = works.length === 0;
    element('find').hidden = works.length <= MANY;
    this.#tellCover(this.#ledger.cover);
    if (works.length === 0) {
      this.#shown = null;
      write(element('summary'), 'PUDN');
      const [title, text, reload] = this.#place.words[this.#isMissing ? 'missing' : 'quiet'];
      write(element('nothing').querySelector('h2'), title);
      write(element('nothing').querySelector('p'), text);
      element('reload').hidden = !reload;
      return;
    }
    const sum = (meter) => speed(works.reduce((total, work) => total + work[meter].rate(this.#now), 0));
    write(element('summary'), `${works.length === 1 ? 'One object' : `${count(works.length)} objects`}, down ${sum('down')}, up ${sum('up')}`);
    const wantedFirst = this.#wanted && works.find(({ root }) => root === this.#wanted);
    if (wantedFirst) {
      this.#selected = wantedFirst.id;
      this.#isChosen = true;
      this.#wanted = '';
    }
    const hasMoved = this.#followMoving(works);
    this.#shown = this.#ledger.works.get(this.#selected);
    const wanted = works.length > MANY ? element('find').value.trim().toLowerCase() : '';
    this.#table.update(wanted ? works.filter(({ name, root }) => name.toLowerCase().includes(wanted) || root.startsWith(wanted)) : works, ({ id }) => id, this.#selected);
    if (hasMoved) this.#table.reveal(this.#selected);
    this.#views.get(this.#kind).show(this.#shown, this.#now);
  }
}

const place = createPlace(location.search);
place.dress();
const panel = new Panel(place);
panel.obey(await readPolicy());
panel.watch();
