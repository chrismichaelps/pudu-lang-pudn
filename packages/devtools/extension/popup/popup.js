// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
const SIGNS = {
  programs: () => 'A program in it downloads or shares objects.',
  site: () => 'The site publishes its own pages as objects, and this browser keeps their blocks.',
  links: (count) => (count === 1 ? 'It holds one PUDN link.' : `It holds ${count} PUDN links.`)
};

const element = (selector) => document.querySelector(selector);

async function lookAt(tab) {
  return chrome.tabs.sendMessage(tab.id, { ask: 'look' }, { frameId: 0 });
}

function show(found) {
  const signs = Object.entries(SIGNS).filter(([sign]) => found[sign]).map(([sign, describe]) => describe(found[sign]));
  const uses = signs.length > 0;
  element('h1').textContent = uses ? 'This page uses PUDN' : 'This page does not use PUDN';
  element('#signs').textContent = uses ? signs.join(' ') : 'No program, page object or link was found in it.';
  element('#hint').hidden = !uses;
  element('#watch').hidden = !uses;
  if (uses) element('img').src = '/icons/on-128.png';
}

/** Open the live view of a tab, or bring it forward when it is open already. */
async function watch(tab) {
  const place = `?tab=${tab.id}`;
  const open = chrome.extension.getViews({ type: 'tab' }).find(({ location }) => location.pathname === '/panel/index.html' && location.search === place);
  if (open) await chrome.windows.update((await open.chrome.windows.getCurrent()).id, { focused: true });
  else await chrome.windows.create({ url: `/panel/index.html${place}`, type: 'popup', width: 1040, height: 800 });
  window.close();
}

const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
element('#watch').addEventListener('click', () => void watch(tab));

let found = null;
try {
  found = await lookAt(tab);
  show(found);
} catch {
  element('h1').textContent = 'This page cannot be read';
  element('#signs').textContent = 'The browser keeps extensions away from its own pages. A page that was open before the extension was installed has to be loaded again.';
}

/* Where objects move, the live view is what a reader came for. Links alone move nothing yet. */
if (found?.programs || found?.site) await watch(tab);
