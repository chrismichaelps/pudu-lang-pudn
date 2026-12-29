// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el } from '../parts/dom.js';
import { createWay } from './way.js';

const FILE_NAME = 'pudn-recording.json';
const PAGE_WORDS = {
  missing: ['The page is not followed yet', 'It was closed, it was open before these tools were ready, or it is a page of the browser itself.', true],
  quiet: ['No PUDN activity on this page', 'Objects appear here as soon as the page downloads or shares one, or when the site keeps its own pages as objects.', false]
};
const APP_WORDS = {
  missing: ['The library cannot be followed', 'PUDN could not open it, or another copy of the app is using it.', false],
  quiet: ['Nothing in the library yet', 'Add a link or share a file, and its blocks appear here as they move.', false]
};

const matchTheme = (theme) => { document.documentElement.dataset.theme = theme === 'dark' ? 'dark' : 'light'; };

/** A browser, which gives and takes files in the way of any page. */
class BrowserPlace {
  words = PAGE_WORDS;
  wanted = '';

  save(text) {
    const address = URL.createObjectURL(new Blob([text], { type: 'application/json' }));
    el('a', { href: address, download: FILE_NAME }).click();
    setTimeout(() => URL.revokeObjectURL(address), 1000);
  }

  /** The text of a file the reader chooses, or an empty text for none. */
  pick() {
    return new Promise((resolve) => {
      const field = document.getElementById('file');
      field.value = '';
      field.onchange = () => resolve(field.files[0]?.text() ?? '');
      field.oncancel = () => resolve('');
      field.click();
    });
  }
}

class ToolsPlace extends BrowserPlace {
  way = createWay('tools');

  dress() {
    matchTheme(chrome.devtools?.panels.themeName);
    chrome.devtools?.panels.setThemeChangeHandler?.(matchTheme);
  }
}

class TabPlace extends BrowserPlace {
  constructor(tab) {
    super();
    this.way = createWay('tab', tab);
  }

  dress() {
    const dark = matchMedia('(prefers-color-scheme: dark)');
    const match = () => matchTheme(dark.matches ? 'dark' : 'light');
    dark.addEventListener('change', match);
    match();
  }
}

/** The app on a computer, whose page holds this one and does for it what only the app may do. */
class AppPlace {
  words = APP_WORDS;
  #host = parent.pudnTools;
  way = createWay('app', this.#host);

  /** The root of the object to show first. */
  get wanted() { return this.#host.wanted; }

  dress() {
    matchTheme('dark');
    document.documentElement.dataset.place = 'app';
    addEventListener('keydown', ({ key }) => key === 'Escape' && this.#host.leave());
    /* A file dropped here must not take the place of the panel */
    for (const name of ['dragover', 'drop']) addEventListener(name, (event) => event.preventDefault());
  }

  save(text) { return this.#host.save(text); }
  pick() { return this.#host.pick(); }
}

const PLACES = { tools: () => new ToolsPlace(), tab: (tab) => new TabPlace(tab), app: () => new AppPlace() };

/**
 * Make the place the panel is shown in, which the address of the panel tells. All kinds have a
 * `way`, `words`, the root that is `wanted`, `dress()`, `save(text)` and `pick()`.
 */
export function createPlace(address) {
  const asked = new URLSearchParams(address);
  const tab = Number(asked.get('tab'));
  const kind = tab ? 'tab' : asked.get('in');
  return (Object.hasOwn(PLACES, kind) ? PLACES[kind] : PLACES.tools)(tab);
}
