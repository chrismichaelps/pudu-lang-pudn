// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { createFeed } from './bridge/index.js';
import { saveRecording } from './bridge/recording.js';
import { Ledger } from './model/ledger.js';
import { createStatus } from './model/status.js';
import { el, write } from './parts/dom.js';
import { bytes, count, percent, speed } from './parts/format.js';
import { Table } from './parts/table.js';
import { createView, titleOf, viewKinds } from './views/index.js';

const DRAW_MS = 250;
const element = (id) => document.getElementById(id);

const NOTHING = {
  missing: ['The page is not followed yet', 'It was open before the developer tools were ready, or it is a page of the browser itself.', true],
  quiet: ['No PUDN activity on this page', 'Objects appear here as soon as the page downloads or shares one, or when the site keeps its own pages as objects.', false]
};

/** Holds what is shown: a feed, what it reported, and what the reader chose. */
class Panel {
  #ledger = new Ledger();
  #feed = null;
  #isLive = true;
  #isMissing = true;
  #selected = null;
  #kind = viewKinds[0];
  #views = new Map();
  #tabs = new Map();
  #now = 0;
  #table = new Table('Objects', [
    { title: 'Name', value: ({ name }) => name, wide: true },
    { title: 'Size', number: true, value: ({ size, isReady }) => (isReady ? bytes(size) : '\u2013') },
    { title: 'Here', number: true, fill: (cell, work) => this.#progress(cell, work) },
    { title: 'State', fill: (cell, work) => this.#status(cell, work) },
    { title: 'Down', number: true, value: ({ down }) => speed(down.rate(this.#now)) },
    { title: 'Up', number: true, value: ({ up }) => speed(up.rate(this.#now)) },
    { title: 'Sources', number: true, value: ({ connected, sources, info }) => `${count(connected)} of ${count(info?.peersKnown ?? sources.size)}` },
    { title: 'Takers', number: true, hint: 'Peers that take blocks from here', value: ({ listeners }) => count(listeners) }
  ], { onSelect: (id) => this.#select(id) });

  constructor() {
    element('works').append(this.#table.element);
    for (const kind of viewKinds) {
      const tab = el('button', { type: 'button', role: 'tab', id: `tab-${kind}`, text: titleOf(kind), 'aria-controls': 'view', on: { click: () => this.#turnTo(kind) } });
      this.#tabs.set(kind, tab);
      element('tabs').append(tab);
    }
    element('tabs').addEventListener('keydown', (event) => this.#step(event));
    element('reload').addEventListener('click', () => chrome.devtools.inspectedWindow.reload({}));
    element('open').addEventListener('click', () => element('file').click());
    element('file').addEventListener('change', () => void this.#open());
    element('save').addEventListener('click', () => this.#save());
    element('live').addEventListener('click', () => this.follow('page'));
    this.#turnTo(this.#kind);
    setInterval(() => this.#draw(), DRAW_MS);
    addEventListener('resize', () => this.#draw());
  }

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
      this.#ledger.add(batch);
    }, () => {
      this.#isMissing = true;
      this.#ledger = new Ledger();
    });
    this.#draw();
  }

  #complain(text) {
    element('problem').hidden = text === '';
    element('problem').textContent = text;
  }

  async #open() {
    const [file] = element('file').files;
    element('file').value = '';
    if (!file) return;
    try {
      this.follow('recording', await file.text());
    } catch (error) {
      this.#complain(error instanceof SyntaxError ? 'This file is not a PUDN recording.' : error.message);
    }
  }

  #save() {
    const address = URL.createObjectURL(new Blob([saveRecording(this.#ledger)], { type: 'application/json' }));
    el('a', { href: address, download: 'pudn-recording.json' }).click();
    setTimeout(() => URL.revokeObjectURL(address), 1000);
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

  #draw() {
    this.#now = this.#ledger.clock(this.#isLive);
    const works = [...this.#ledger.works.values()];
    element('content').hidden = works.length === 0;
    element('nothing').hidden = works.length > 0;
    element('save').disabled = works.length === 0;
    if (works.length === 0) {
      write(element('summary'), 'PUDN');
      const [title, text, reload] = NOTHING[this.#isMissing ? 'missing' : 'quiet'];
      write(element('nothing').querySelector('h2'), title);
      write(element('nothing').querySelector('p'), text);
      element('reload').hidden = !reload;
      return;
    }
    const sum = (meter) => speed(works.reduce((total, work) => total + work[meter].rate(this.#now), 0));
    write(element('summary'), `${works.length === 1 ? 'One object' : `${count(works.length)} objects`}, down ${sum('down')}, up ${sum('up')}`);
    if (!this.#ledger.works.has(this.#selected)) this.#selected = works[0].id;
    this.#table.update(works, ({ id }) => id, this.#selected);
    this.#views.get(this.#kind).show(this.#ledger.works.get(this.#selected), this.#now);
  }
}

const matchTheme = (theme) => { document.documentElement.dataset.theme = theme === 'dark' ? 'dark' : 'light'; };
matchTheme(chrome.devtools?.panels.themeName);
chrome.devtools?.panels.setThemeChangeHandler?.(matchTheme);

new Panel().follow('page');
