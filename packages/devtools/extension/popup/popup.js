// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
const SIGNS = {
  programs: () => 'A program in it downloads or shares objects.',
  site: () => 'The site publishes its own pages as objects, and this browser keeps their blocks.',
  links: (count) => (count === 1 ? 'It holds one PUDN link.' : `It holds ${count} PUDN links.`)
};

const element = (selector) => document.querySelector(selector);

async function lookAt() {
  const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  return chrome.tabs.sendMessage(tab.id, 'look', { frameId: 0 });
}

function show(found) {
  const signs = Object.entries(SIGNS).filter(([sign]) => found[sign]).map(([sign, describe]) => describe(found[sign]));
  const uses = signs.length > 0;
  element('h1').textContent = uses ? 'This page uses PUDN' : 'This page does not use PUDN';
  element('#signs').textContent = uses ? signs.join(' ') : 'No program, page object or link was found in it.';
  element('#hint').hidden = !uses;
  if (uses) element('img').src = '/icons/on-128.png';
}

try {
  show(await lookAt());
} catch {
  element('h1').textContent = 'This page cannot be read';
  element('#signs').textContent = 'The browser keeps extensions away from its own pages. A page that was open before the extension was installed has to be loaded again.';
}
